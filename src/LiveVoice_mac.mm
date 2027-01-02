#include "LiveVoice.h"

#include <QElapsedTimer>
#include <QMetaObject>
#include <QTimer>

#import <AVFoundation/AVFoundation.h>
#import <Foundation/Foundation.h>
#import <Speech/Speech.h>

#include <cstdint>
#include <functional>
#include <mutex>

#if __has_feature(objc_arc)
#define LV_RETAIN(x) (x)
#define LV_RELEASE(x) do { (x) = nil; } while (0)
#else
#define LV_RETAIN(x) [(x) retain]
#define LV_RELEASE(x) do { [(x) release]; (x) = nil; } while (0)
#endif

namespace {

// Returned with +1 retain count under MRC; caller must LV_RELEASE.
SFSpeechRecognizer *createRecognizer() {
    SFSpeechRecognizer *rec = [[SFSpeechRecognizer alloc] init];
    if (!rec) {
        NSLocale *enUS = [NSLocale localeWithLocaleIdentifier:@"en-US"];
        rec = [[SFSpeechRecognizer alloc] initWithLocale:enUS];
    }
    return rec;
}

// Safely bridges callbacks from arbitrary AVFoundation/Speech/TCC dispatch
// queues back onto the Qt thread owning LiveVoice.
struct CallbackBridge {
    std::mutex mu;
    LiveVoice *owner = nullptr;
};

void postToMain(const std::shared_ptr<CallbackBridge> &bridge, std::function<void(LiveVoice *)> fn) {
    std::lock_guard<std::mutex> lock(bridge->mu);
    if (!bridge->owner) return;
    LiveVoice *target = bridge->owner;
    QMetaObject::invokeMethod(
        target,
        [bridge, fn = std::move(fn)]() {
            LiveVoice *live = nullptr;
            {
                std::lock_guard<std::mutex> inner(bridge->mu);
                live = bridge->owner;
            }
            if (live) fn(live);
        },
        Qt::QueuedConnection);
}

constexpr int kStopFinalizeTimeoutMs = 1500;

} // namespace

struct LiveVoice::Impl {
    std::shared_ptr<CallbackBridge> bridge = std::make_shared<CallbackBridge>();
    SFSpeechRecognizer *recognizer = nullptr;
    SFSpeechAudioBufferRecognitionRequest *request = nullptr;
    SFSpeechRecognitionTask *task = nullptr;
    AVAudioEngine *audioEngine = nullptr;
    bool tapInstalled = false;

    bool active = false;
    bool audioStarted = false;
    bool stopping = false;
    uint64_t generation = 0;
    LiveVoiceTranscript transcript;
    QString lastEmitted;
    QString lastRawText;
    QElapsedTimer lastResultTimer;
    QTimer *stopTimer = nullptr;

    void stopAudio() {
        @autoreleasepool {
            if (audioEngine) {
                if (tapInstalled) {
                    [audioEngine.inputNode removeTapOnBus:0];
                    tapInstalled = false;
                }
                if (audioEngine.isRunning) {
                    [audioEngine stop];
                }
            }
            if (request) {
                [request endAudio];
            }
        }
    }

    void teardown(bool cancelTask) {
        if (stopTimer) stopTimer->stop();
        @autoreleasepool {
            stopAudio();
            if (task) {
                if (cancelTask) {
                    [task cancel];
                }
                LV_RELEASE(task);
            }
            LV_RELEASE(request);
            LV_RELEASE(audioEngine);
            LV_RELEASE(recognizer);
        }
        audioStarted = false;
        stopping = false;
    }

    void fail(LiveVoice *self, const QString &message) {
        ++generation;
        teardown(true);
        active = false;
        transcript.clear();
        lastEmitted.clear();
        lastRawText.clear();
        lastResultTimer.invalidate();
        emit self->failed(message);
    }

    void finish(LiveVoice *self, const QString &text) {
        ++generation;
        teardown(false);
        active = false;
        transcript.clear();
        lastEmitted.clear();
        lastRawText.clear();
        lastResultTimer.invalidate();
        emit self->finalText(text);
    }

    void requestSpeechPermissionAndStart(LiveVoice *self, uint64_t gen) {
        if (gen != generation || !active) return;

        @autoreleasepool {
            const SFSpeechRecognizerAuthorizationStatus status = [SFSpeechRecognizer authorizationStatus];
            if (status == SFSpeechRecognizerAuthorizationStatusAuthorized) {
                beginRecognition(self, gen);
                return;
            }
            if (status == SFSpeechRecognizerAuthorizationStatusDenied ||
                status == SFSpeechRecognizerAuthorizationStatusRestricted) {
                fail(self, QStringLiteral("Speech recognition access is denied. Enable it in System Settings → Privacy & Security → Speech Recognition."));
                return;
            }

            auto b = bridge;
            [SFSpeechRecognizer requestAuthorization:^(SFSpeechRecognizerAuthorizationStatus newStatus) {
                postToMain(b, [gen, newStatus](LiveVoice *live) {
                    if (gen != live->m_impl->generation || !live->m_impl->active) return;
                    if (newStatus == SFSpeechRecognizerAuthorizationStatusAuthorized) {
                        live->m_impl->beginRecognition(live, gen);
                    } else {
                        live->m_impl->fail(
                            live,
                            QStringLiteral("Speech recognition access is denied. Enable it in System Settings → Privacy & Security → Speech Recognition."));
                    }
                });
            }];
        }
    }

    void beginRecognition(LiveVoice *self, uint64_t gen) {
        if (gen != generation || !active) return;

        @autoreleasepool {
            SFSpeechRecognizer *rec = createRecognizer();
            if (!rec || !rec.isAvailable) {
                LV_RELEASE(rec);
                fail(self, QStringLiteral("Speech recognition is not available on this Mac right now."));
                return;
            }

            SFSpeechAudioBufferRecognitionRequest *req = [[SFSpeechAudioBufferRecognitionRequest alloc] init];
            req.shouldReportPartialResults = YES;
            if (rec.supportsOnDeviceRecognition) {
                req.requiresOnDeviceRecognition = YES;
            }

            AVAudioEngine *engine = [[AVAudioEngine alloc] init];
            AVAudioInputNode *inputNode = engine.inputNode;
            AVAudioFormat *format = [inputNode outputFormatForBus:0];
            if (!format || format.sampleRate <= 0 || format.channelCount == 0) {
                LV_RELEASE(engine);
                LV_RELEASE(req);
                LV_RELEASE(rec);
                fail(self, QStringLiteral("No working microphone input was found."));
                return;
            }

            bool tapOk = false;
            @try {
                [inputNode installTapOnBus:0
                                bufferSize:1024
                                    format:format
                                     block:^(AVAudioPCMBuffer *buffer, AVAudioTime * /*when*/) {
                                         [req appendAudioPCMBuffer:buffer];
                                     }];
                tapOk = true;
            } @catch (NSException *ex) {
                const QString reason = ex.reason ? QString::fromNSString(ex.reason)
                                                 : QStringLiteral("Could not open the microphone input.");
                LV_RELEASE(engine);
                LV_RELEASE(req);
                LV_RELEASE(rec);
                fail(self, reason);
                return;
            }

            [engine prepare];
            NSError *startError = nil;
            if (![engine startAndReturnError:&startError]) {
                if (tapOk) [inputNode removeTapOnBus:0];
                const QString msg = (startError && startError.localizedDescription)
                                        ? QString::fromNSString(startError.localizedDescription)
                                        : QStringLiteral("Could not start audio capture.");
                LV_RELEASE(engine);
                LV_RELEASE(req);
                LV_RELEASE(rec);
                fail(self, msg);
                return;
            }

            auto b = bridge;
            SFSpeechRecognitionTask *recTask = [rec
                recognitionTaskWithRequest:req
                             resultHandler:^(SFSpeechRecognitionResult *result, NSError *error) {
                                 QString text;
                                 bool hasResult = false;
                                 bool isFinal = false;
                                 if (result) {
                                     hasResult = true;
                                     NSString *formatted = result.bestTranscription.formattedString;
                                     if (formatted) text = QString::fromNSString(formatted);
                                     isFinal = result.isFinal;
                                 }

                                 bool hasError = (error != nil);
                                 int errCode = 0;
                                 QString errMsg;
                                 if (error) {
                                     errCode = static_cast<int>(error.code);
                                     NSString *desc = error.localizedDescription;
                                     errMsg = desc ? QString::fromNSString(desc)
                                                   : QStringLiteral("Speech recognition failed.");
                                 }

                                 postToMain(b, [gen, hasResult, text, isFinal, hasError, errCode, errMsg](LiveVoice *live) {
                                     live->m_impl->handleResult(live, gen, hasResult, text, isFinal, hasError, errCode, errMsg);
                                 });
                             }];

            if (!recTask) {
                [inputNode removeTapOnBus:0];
                [engine stop];
                LV_RELEASE(engine);
                LV_RELEASE(req);
                LV_RELEASE(rec);
                fail(self, QStringLiteral("Could not start speech recognition task."));
                return;
            }

            recognizer = rec;
            request = req;
            audioEngine = engine;
            tapInstalled = tapOk;
            task = LV_RETAIN(recTask);
            audioStarted = true;
            transcript.clear();
            lastEmitted.clear();
            lastResultTimer.invalidate();

            emit self->started();
        }
    }

    void handleResult(LiveVoice *self,
                      uint64_t gen,
                      bool hasResult,
                      const QString &text,
                      bool isFinal,
                      bool hasError,
                      int errCode,
                      const QString &errMsg) {
        if (gen != generation || !active) return;

        if (hasResult) {
            const qint64 elapsedMs = lastResultTimer.isValid() ? lastResultTimer.elapsed() : 0;
            const QString combined = transcript.update(text, isFinal, elapsedMs);
            const QString trimmed = text.trimmed();
            if (!trimmed.isEmpty() && trimmed != lastRawText) {
                lastRawText = trimmed;
                lastResultTimer.restart();
            }
            if (isFinal) {
                finish(self, combined);
                return;
            }
            if (combined != lastEmitted) {
                lastEmitted = combined;
                emit self->partialText(lastEmitted);
            }
        }

        if (hasError) {
            // When stopping, Apple's Speech framework often reports an error
            // (e.g. code 1110 "No speech detected" or 203/216) instead of a
            // final result. Deliver whatever partial text we already have.
            if (stopping || errCode == 1110) {
                finish(self, transcript.combined());
            } else {
                fail(self, errMsg);
            }
        }
    }
};

LiveVoice::LiveVoice(QObject *parent)
    : QObject(parent), m_impl(std::make_unique<Impl>()) {
    {
        std::lock_guard<std::mutex> lock(m_impl->bridge->mu);
        m_impl->bridge->owner = this;
    }
    m_impl->stopTimer = new QTimer(this);
    m_impl->stopTimer->setSingleShot(true);
    m_impl->stopTimer->setInterval(kStopFinalizeTimeoutMs);
    connect(m_impl->stopTimer, &QTimer::timeout, this, [this] {
        if (m_impl->active && m_impl->stopping) {
            m_impl->finish(this, m_impl->transcript.combined());
        }
    });
}

LiveVoice::~LiveVoice() {
    {
        std::lock_guard<std::mutex> lock(m_impl->bridge->mu);
        m_impl->bridge->owner = nullptr;
    }
    ++m_impl->generation;
    m_impl->teardown(true);
    m_impl->active = false;
}

bool LiveVoice::isAvailable() {
    @autoreleasepool {
        SFSpeechRecognizer *rec = createRecognizer();
        const bool ok = (rec != nil && rec.isAvailable);
        LV_RELEASE(rec);
        return ok;
    }
}

bool LiveVoice::isActive() const {
    return m_impl->active;
}

void LiveVoice::start() {
    if (m_impl->active) return;

    m_impl->active = true;
    m_impl->stopping = false;
    m_impl->audioStarted = false;
    m_impl->transcript.clear();
    m_impl->lastEmitted.clear();
    m_impl->lastResultTimer.invalidate();
    const uint64_t gen = ++m_impl->generation;

    @autoreleasepool {
        const AVAuthorizationStatus micStatus = [AVCaptureDevice authorizationStatusForMediaType:AVMediaTypeAudio];
        if (micStatus == AVAuthorizationStatusAuthorized) {
            m_impl->requestSpeechPermissionAndStart(this, gen);
            return;
        }
        if (micStatus == AVAuthorizationStatusDenied || micStatus == AVAuthorizationStatusRestricted) {
            m_impl->fail(this, QStringLiteral("Microphone access is denied. Enable it in System Settings → Privacy & Security → Microphone."));
            return;
        }

        auto b = m_impl->bridge;
        [AVCaptureDevice requestAccessForMediaType:AVMediaTypeAudio
                                 completionHandler:^(BOOL granted) {
                                     postToMain(b, [gen, granted](LiveVoice *live) {
                                         if (gen != live->m_impl->generation || !live->m_impl->active) return;
                                         if (granted) {
                                             live->m_impl->requestSpeechPermissionAndStart(live, gen);
                                         } else {
                                             live->m_impl->fail(
                                                 live,
                                                 QStringLiteral("Microphone access is denied. Enable it in System Settings → Privacy & Security → Microphone."));
                                         }
                                     });
                                 }];
    }
}

void LiveVoice::stop() {
    if (!m_impl->active || m_impl->stopping) return;

    if (!m_impl->audioStarted) {
        // Stopped while still awaiting OS permission dialogs.
        m_impl->finish(this, QString());
        return;
    }

    m_impl->stopping = true;
    m_impl->stopAudio();
    m_impl->stopTimer->start();
}

void LiveVoice::cancel() {
    if (!m_impl->active) return;

    ++m_impl->generation;
    m_impl->teardown(true);
    m_impl->active = false;
    m_impl->transcript.clear();
    m_impl->lastEmitted.clear();
    m_impl->lastResultTimer.invalidate();
    emit cancelled();
}

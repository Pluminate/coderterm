#pragma once
#include <QObject>
#include <QString>
#include <QStringList>
#include <memory>

// Accumulates streaming speech-recognition results across utterance resets.
// Apple's on-device SFSpeechRecognizer often clears or restarts its partial
// transcript after a brief silence; this buffer commits the prior utterance
// instead of discarding it.
struct LiveVoiceTranscript {
    QString committed;
    QString current;

    void clear() {
        committed.clear();
        current.clear();
    }

    QString combined() const {
        if (committed.isEmpty()) return current;
        if (current.isEmpty()) return committed;
        return committed + (endsWithPunctuation(committed) ? QStringLiteral(" ") : QStringLiteral(", ")) + current;
    }

    QString update(const QString &rawText, bool isFinal, qint64 elapsedMs = 0) {
        const QString text = rawText.trimmed();
        if (text.isEmpty()) {
            if (!current.isEmpty()) {
                committed = combined();
                current.clear();
            }
            return combined();
        }

        if (!current.isEmpty() && isUtteranceReset(current, text, elapsedMs)) {
            committed = combined();
        }
        current = text;
        if (isFinal) {
            committed = combined();
            current.clear();
        }
        return combined();
    }

    static bool isUtteranceReset(const QString &prev, const QString &next, qint64 elapsedMs) {
        const QStringList prevWords = normalizedWords(prev);
        const QStringList nextWords = normalizedWords(next);
        if (prevWords.isEmpty() || nextWords.isEmpty()) return false;

        if (nextWords.first() == prevWords.first()) return false;
        if (nextWords.size() >= 2 && nextWords.at(1) == prevWords.first()) return false;
        if (prevWords.size() >= 2 && prevWords.at(1) == nextWords.first()) return false;

        if (prevWords.size() >= 2 && nextWords.size() < prevWords.size()) return true;
        if (elapsedMs >= 1500) return true;

        if (prevWords.size() >= 3) {
            for (const QString &w : nextWords) {
                if (prevWords.contains(w)) return false;
            }
            return true;
        }
        return false;
    }

private:
    static bool endsWithPunctuation(const QString &s) {
        if (s.isEmpty()) return false;
        const QChar last = s.at(s.size() - 1);
        return last == QLatin1Char(',') || last == QLatin1Char('.') ||
               last == QLatin1Char('!') || last == QLatin1Char('?') ||
               last == QLatin1Char(';') || last == QLatin1Char(':');
    }

    static QStringList normalizedWords(const QString &s) {
        QStringList out;
        QString cur;
        for (const QChar ch : s) {
            if (ch.isLetterOrNumber() || ch == QLatin1Char('\'')) {
                cur.append(ch.toLower());
            } else if (!cur.isEmpty()) {
                out.append(cur);
                cur.clear();
            }
        }
        if (!cur.isEmpty()) out.append(cur);
        return out;
    }
};

// Native live speech-to-text backend that streams partial transcripts as the
// user speaks and emits a final transcript when stopped.
//
// Backends: Apple Speech.framework + AVAudioEngine on macOS (LiveVoice_mac.mm),
// unavailable stub elsewhere (LiveVoice_none.cpp).
class LiveVoice : public QObject {
    Q_OBJECT
public:
    explicit LiveVoice(QObject *parent = nullptr);
    ~LiveVoice() override;

    static bool isAvailable();
    bool isActive() const;

    void start();
    void stop();
    void cancel();

signals:
    void started();
    void partialText(const QString &text);
    void finalText(const QString &text);
    void failed(const QString &error);
    void cancelled();

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

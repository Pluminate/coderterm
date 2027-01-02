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
    static constexpr qint64 kSilencePauseMs = 1500;

    QString committed;
    QString current;
    QList<int> pauseWordCounts;

    void clear() {
        committed.clear();
        current.clear();
        pauseWordCounts.clear();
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
                pauseWordCounts.clear();
            }
            return combined();
        }

        if (!current.isEmpty()) {
            if (isUtteranceReset(current, text, elapsedMs)) {
                committed = combined();
                pauseWordCounts.clear();
            } else if (elapsedMs >= kSilencePauseMs) {
                const int prevCount = normalizedWords(current).size();
                const int nextCount = normalizedWords(text).size();
                if (prevCount > 0 && nextCount > prevCount &&
                    (pauseWordCounts.isEmpty() || pauseWordCounts.last() < prevCount)) {
                    pauseWordCounts.append(prevCount);
                }
            }
        }

        if (!pauseWordCounts.isEmpty()) {
            const int nextCount = normalizedWords(text).size();
            while (!pauseWordCounts.isEmpty() && pauseWordCounts.last() >= nextCount) {
                pauseWordCounts.removeLast();
            }
        }

        current = applyPauseCommas(text, pauseWordCounts);
        if (isFinal) {
            committed = combined();
            current.clear();
            pauseWordCounts.clear();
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
        if (elapsedMs >= kSilencePauseMs) return true;

        if (prevWords.size() >= 3) {
            for (const QString &w : nextWords) {
                if (prevWords.contains(w)) return false;
            }
            return true;
        }
        return false;
    }

private:
    static bool isPunctuation(QChar ch) {
        return ch == QLatin1Char(',') || ch == QLatin1Char('.') ||
               ch == QLatin1Char('!') || ch == QLatin1Char('?') ||
               ch == QLatin1Char(';') || ch == QLatin1Char(':');
    }

    static bool endsWithPunctuation(const QString &s) {
        return !s.isEmpty() && isPunctuation(s.at(s.size() - 1));
    }

    static QString applyPauseCommas(const QString &s, const QList<int> &wordCounts) {
        if (wordCounts.isEmpty()) return s;
        QString out;
        out.reserve(s.size() + wordCounts.size());
        int wordIndex = 0;
        int pauseIdx = 0;
        bool inWord = false;
        for (int i = 0; i < s.size(); ++i) {
            const QChar ch = s.at(i);
            const bool isWordChar = ch.isLetterOrNumber() || ch == QLatin1Char('\'');
            if (isWordChar) {
                if (!inWord) {
                    inWord = true;
                    ++wordIndex;
                }
            } else if (inWord) {
                inWord = false;
                if (pauseIdx < wordCounts.size() && wordIndex == wordCounts.at(pauseIdx)) {
                    if (!isPunctuation(ch)) {
                        out.append(QLatin1Char(','));
                    }
                    ++pauseIdx;
                }
            }
            out.append(ch);
        }
        return out;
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

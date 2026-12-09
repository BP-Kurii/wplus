#pragma once

#include <QString>
#include <QStringList>

#include <vector>

namespace speech {

// One speech-to-text engine (Whisper, Vosk). Used from one worker thread at a time.
class Recognizer
{
public:
    virtual ~Recognizer() = default;
    // The text of one utterance (16 kHz mono). `prompt` is the text before it (Whisper keeps
    // the style: punctuation, capitals, words of the document).
    virtual QString recognize(const std::vector<float> &samples, const QString &prompt) = 0;
    // Where it runs, for the settings page and the status bar ("CPU", "CUDA0 (RTX 3060)").
    virtual QString device() const = 0;
};

} // namespace speech

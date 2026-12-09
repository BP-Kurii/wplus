#pragma once

#include <cstddef>
#include <vector>

namespace speech {

// Cuts the microphone's samples (16 kHz mono) into utterances at pauses, by the loudness of
// 30 ms frames against the background noise it measures. Each utterance keeps a little of the
// quiet before and after it, so no word is cut off.
class Segmenter
{
public:
    static constexpr int kSampleRate = 16000;

    struct Options
    {
        int endSilenceMs = 700;   // a pause this long ends an utterance
        int maxUtteranceMs = 25000; // longer ones are cut at the next quiet frame (Whisper reads 30 s)
        int minSpeechMs = 250;    // shorter sounds (a click, a cough) are dropped
        int keepMs = 200;         // quiet kept before and after an utterance
        float minLevel = 0.006f;  // the quietest speech (RMS) whatever the noise
    };
    struct Utterance
    {
        std::vector<float> samples;
        int pauseBeforeMs = 0; // the quiet since the previous utterance (or the start)
    };

    Segmenter() = default;
    explicit Segmenter(const Options &options)
        : m_options(options)
    {
    }

    // Appends samples; finished utterances go to `out`.
    void feed(const float *samples, size_t count, std::vector<Utterance> &out);
    // The utterance still being spoken, if any (when the microphone is switched off).
    void flush(std::vector<Utterance> &out);
    bool isSpeaking() const { return m_speaking; }
    float noiseLevel() const { return m_noise; } // RMS of the background, for the log

private:
    static constexpr size_t kFrame = kSampleRate * 30 / 1000;
    void frame(const float *samples, std::vector<Utterance> &out);
    void finish(std::vector<Utterance> &out);

    Options m_options;
    std::vector<float> m_pending;   // samples that do not fill a frame yet
    std::vector<float> m_preRoll;   // the quiet before speech starts
    std::vector<float> m_current;   // the utterance being spoken
    bool m_speaking = false;
    int m_silentFrames = 0;
    int m_speechFrames = 0;
    long long m_quietMs = 0;        // since the previous utterance
    float m_noise = 0.0f;           // the background's level, learned while quiet
};

} // namespace speech

#include "Segmenter.h"

#include <algorithm>
#include <cmath>

namespace speech {

namespace {

constexpr int kFrameMs = 30;

float rms(const float *samples, size_t count)
{
    double sum = 0;
    for (size_t i = 0; i < count; ++i)
        sum += double(samples[i]) * samples[i];
    return float(std::sqrt(sum / double(std::max<size_t>(count, 1))));
}

} // namespace

void Segmenter::feed(const float *samples, size_t count, std::vector<Utterance> &out)
{
    m_pending.insert(m_pending.end(), samples, samples + count);
    size_t at = 0;
    for (; at + kFrame <= m_pending.size(); at += kFrame)
        frame(m_pending.data() + at, out);
    m_pending.erase(m_pending.begin(), m_pending.begin() + static_cast<std::ptrdiff_t>(at));
}

void Segmenter::frame(const float *samples, std::vector<Utterance> &out)
{
    const float level = rms(samples, kFrame);
    // Speech: clearly above the noise. The noise follows quiet frames slowly, and loud ones
    // hardly at all (someone speaking for a long time does not raise it).
    const float threshold = std::max(m_options.minLevel, m_noise * 3.0f);
    const bool loud = level > threshold;
    if (!loud || m_noise == 0.0f)
        m_noise = m_noise == 0.0f ? level : m_noise * 0.95f + level * 0.05f;

    const size_t keep = size_t(m_options.keepMs / kFrameMs) * kFrame;
    if (!m_speaking) {
        m_preRoll.insert(m_preRoll.end(), samples, samples + kFrame);
        if (m_preRoll.size() > keep)
            m_preRoll.erase(m_preRoll.begin(), m_preRoll.end() - static_cast<std::ptrdiff_t>(keep));
        if (!loud) {
            m_quietMs += kFrameMs;
            return;
        }
        m_speaking = true;
        m_current = m_preRoll;
        m_preRoll.clear();
        m_silentFrames = 0;
        m_speechFrames = 0;
    } else {
        m_current.insert(m_current.end(), samples, samples + kFrame);
    }
    if (m_current.empty())
        m_current.insert(m_current.end(), samples, samples + kFrame);
    if (loud) {
        ++m_speechFrames;
        m_silentFrames = 0;
    } else {
        ++m_silentFrames;
    }
    const long long currentMs = static_cast<long long>(m_current.size()) * 1000 / kSampleRate;
    if (m_silentFrames * kFrameMs >= m_options.endSilenceMs
        || (currentMs >= m_options.maxUtteranceMs && !loud)
        || currentMs >= m_options.maxUtteranceMs + 5000)
        finish(out);
}

void Segmenter::finish(std::vector<Utterance> &out)
{
    // The quiet at the end beyond `keepMs` belongs to the next pause.
    const size_t keepFrames = size_t(m_options.keepMs / kFrameMs);
    const size_t trailing = size_t(m_silentFrames) > keepFrames ? (size_t(m_silentFrames) - keepFrames) * kFrame : 0;
    if (trailing > 0 && trailing <= m_current.size())
        m_current.resize(m_current.size() - trailing);
    if (m_speechFrames * kFrameMs >= m_options.minSpeechMs)
        out.push_back({std::move(m_current), int(std::min<long long>(m_quietMs, 1000LL * 3600))});
    m_quietMs = static_cast<long long>(trailing) * 1000 / kSampleRate;
    m_current.clear();
    m_speaking = false;
    m_silentFrames = 0;
    m_speechFrames = 0;
}

void Segmenter::flush(std::vector<Utterance> &out)
{
    if (m_speaking)
        finish(out);
}

} // namespace speech

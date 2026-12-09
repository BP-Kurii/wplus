#include "SpeechSession.h"

#include "WavFile.h"

#include <QDir>
#include <QElapsedTimer>
#include <QMetaObject>

#include <cmath>

namespace speech {

SpeechSession::SpeechSession(QObject *parent)
    : QObject(parent)
{
}

SpeechSession::~SpeechSession()
{
    {
        const std::lock_guard lock(m_mutex);
        m_stopping = true;
    }
    m_wake.notify_all();
    if (m_worker.joinable())
        m_worker.join();
}

void SpeechSession::setPrompt(const QString &prompt)
{
    const std::lock_guard lock(m_mutex);
    m_prompt = prompt;
}

void SpeechSession::releaseRecognizer()
{
    if (m_running)
        return;
    if (m_worker.joinable())
        m_worker.join();
    m_recognizer.reset();
    m_recognizerKey.clear();
}

void SpeechSession::start(RecognizerFactory factory, const QString &key, const QString &microphone)
{
    if (m_running)
        return;
    if (m_worker.joinable())
        m_worker.join(); // a previous run that has ended
    m_wantedKey = key;
    m_stopping = false;
    m_chunks.clear();
    m_running = true;
    m_level = 0.0f;
    m_hearing = false;
    m_worker = std::thread([this, factory = std::move(factory), microphone] { work(factory, microphone); });
}

void SpeechSession::stop()
{
    if (!m_running)
        return;
    // The worker owns the microphone and closes it when it sees this.
    {
        const std::lock_guard lock(m_mutex);
        m_stopping = true;
    }
    m_wake.notify_all();
}

void SpeechSession::work(RecognizerFactory factory, QString microphone)
{
    const auto post = [this](auto function) { QMetaObject::invokeMethod(this, function, Qt::QueuedConnection); };
    const auto end = [&] {
        setState(State::Idle);
        post([this] {
            m_running = false;
            if (m_worker.joinable())
                m_worker.join();
            emit finished();
        });
    };
    QString error;
    if (!m_recognizer || m_recognizerKey != m_wantedKey) {
        setState(State::Loading);
        m_recognizer.reset(); // free the old model before loading the new one
        m_recognizerKey.clear();
        QElapsedTimer loading;
        loading.start();
        m_recognizer = factory(&error);
        if (m_recognizer)
            m_recognizerKey = m_wantedKey;
        post([this, ms = loading.elapsed(), ok = bool(m_recognizer)] {
            emit note(QStringLiteral("model %1 in %2 ms").arg(ok ? QStringLiteral("loaded") : QStringLiteral("failed")).arg(ms));
        });
    } else {
        post([this] { emit note(QStringLiteral("model kept from the last time")); });
    }
    Recognizer *recognizer = m_recognizer.get();
    if (!recognizer) {
        post([this, error] { emit failed(error); });
        end();
        return;
    }
    {
        const std::lock_guard lock(m_mutex);
        if (m_stopping) {
            end();
            return;
        }
    }
    // The microphone is opened from here, after the model: nothing is recorded before.
    QString micError;
    const bool started = m_capture.start(microphone, [this](const float *samples, size_t count) {
        float peak = 0.0f;
        for (size_t i = 0; i < count; ++i)
            peak = std::max(peak, std::fabs(samples[i]));
        float before = m_level.load();
        while (peak > before && !m_level.compare_exchange_weak(before, peak)) {
        }
        {
            const std::lock_guard lock(m_mutex);
            m_chunks.emplace_back(samples, samples + count);
        }
        m_wake.notify_one();
    }, &micError);
    if (!started) {
        post([this, micError] { emit failed(micError); });
        end();
        return;
    }
    setState(State::Listening);
    post([this, device = recognizer->device(), mic = m_capture.deviceName()] { emit ready(device, mic); });

    Segmenter segmenter;
    std::vector<Segmenter::Utterance> utterances;
    for (;;) {
        std::deque<std::vector<float>> chunks;
        bool stopping = false;
        QString prompt;
        {
            std::unique_lock lock(m_mutex);
            m_wake.wait(lock, [this] { return m_stopping || !m_chunks.empty(); });
            chunks.swap(m_chunks);
            stopping = m_stopping;
            prompt = m_prompt;
        }
        for (const std::vector<float> &chunk : chunks)
            segmenter.feed(chunk.data(), chunk.size(), utterances);
        m_hearing = segmenter.isSpeaking();
        if (stopping) {
            m_capture.stop();
            segmenter.flush(utterances);
        }
        for (Segmenter::Utterance &utterance : utterances) {
            // The level of what Whisper gets: too quiet or clipped audio is recognized badly.
            float peak = 0.0f;
            double sum = 0.0;
            for (const float sample : utterance.samples) {
                peak = std::max(peak, std::fabs(sample));
                sum += double(sample) * sample;
            }
            const double rms = std::sqrt(sum / double(std::max<size_t>(1, utterance.samples.size())));
            QString saved;
            if (!m_recordings.isEmpty() && QDir().mkpath(m_recordings)) {
                saved = QDir(m_recordings).filePath(QStringLiteral("utterance-%1.wav").arg(m_recordingNumber % 10));
                ++m_recordingNumber;
                if (!writeWav(saved, utterance.samples))
                    saved.clear();
            }
            post([this, peak, rms, noise = segmenter.noiseLevel(), saved] {
                emit note(QStringLiteral("level: peak %1, rms %2, noise %3%4")
                              .arg(peak, 0, 'f', 3).arg(rms, 0, 'f', 4).arg(noise, 0, 'f', 4)
                              .arg(saved.isEmpty() ? QString() : QStringLiteral(", saved as ") + QDir::toNativeSeparators(saved)));
            });
            QElapsedTimer timer;
            timer.start();
            setState(State::Recognizing);
            const QString text = recognizer->recognize(utterance.samples, prompt);
            setState(State::Listening);
            prompt += QLatin1Char(' ') + text; // the next utterance continues this one
            post([this, ms = timer.elapsed(), length = qint64(utterance.samples.size()) * 1000 / Segmenter::kSampleRate,
                  pause = utterance.pauseBeforeMs, text] {
                emit note(QStringLiteral("utterance %1 ms (pause before %2 ms) recognized in %3 ms: \"%4\"")
                              .arg(length).arg(pause).arg(ms).arg(text));
            });
            post([this, text, pause = utterance.pauseBeforeMs] { emit recognized(text, pause); });
        }
        utterances.clear();
        if (stopping)
            break;
    }
    m_capture.stop();
    m_hearing = false;
    setState(State::Idle);
    end();
}

} // namespace speech

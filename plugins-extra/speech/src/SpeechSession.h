#pragma once

#include "AudioCapture.h"
#include "Recognizer.h"
#include "Segmenter.h"

#include <QObject>
#include <QString>

#include <atomic>
#include <condition_variable>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

namespace speech {

// Listens to the microphone and recognizes one utterance after another on a worker thread.
// The recognizer is made on that thread too (loading a model takes a moment). Results come
// back on the thread the session lives on.
class SpeechSession : public QObject
{
    Q_OBJECT

public:
    using RecognizerFactory = std::function<std::unique_ptr<Recognizer>(QString *error)>;
    explicit SpeechSession(QObject *parent = nullptr);
    ~SpeechSession() override;

    // Starts listening; the factory runs on the worker, unless the recognizer of the last run
    // was made for the same `key` (model, language, GPU): it is kept, loading takes long.
    void start(RecognizerFactory factory, const QString &key, const QString &microphone = {});
    // Keeps the last 10 utterances as utterance-<n>.wav in `folder` (diagnosis); empty: none.
    // Set before start().
    void setRecordingsFolder(const QString &folder) { m_recordings = folder; }
    // Frees the kept recognizer (when nothing runs).
    void releaseRecognizer();
    bool hasRecognizer() const { return m_recognizer != nullptr; }
    // Stops listening; what was said last is still recognized and reported.
    void stop();
    bool isRunning() const { return m_running; }
    // The text Whisper continues (the document before the caret), set before each utterance.
    void setPrompt(const QString &prompt);
    // The loudest sample (0..1) since the last call, for a level meter; any thread.
    float takeLevel() { return m_level.exchange(0.0f); }
    // Whether the current sound counts as speech (above the background noise).
    bool isHearingSpeech() const { return m_hearing.load(); }
    enum class State { Idle, Loading, Listening, Recognizing };
    State state() const { return m_state.load(); }

signals:
    void ready(const QString &device, const QString &microphone); // the model is loaded, listening
    void recognized(const QString &text, int pauseBeforeMs);
    void failed(const QString &error);
    void finished(); // the worker has ended (after stop() or a failure)
    void note(const QString &text); // for the plugin's log: what the worker did

private:
    void work(RecognizerFactory factory, QString microphone);
    void setState(State state) { m_state = state; }

    AudioCapture m_capture; // used by the worker only
    std::thread m_worker;
    std::mutex m_mutex;
    std::condition_variable m_wake;
    std::deque<std::vector<float>> m_chunks; // from the audio thread
    bool m_stopping = false;
    bool m_running = false;
    QString m_prompt;
    std::atomic<float> m_level{0.0f};
    std::atomic<bool> m_hearing{false};
    std::atomic<State> m_state{State::Idle};
    std::unique_ptr<Recognizer> m_recognizer; // the worker's while it runs
    QString m_recognizerKey;
    QString m_wantedKey;
    QString m_recordings;
    int m_recordingNumber = 0;
};

} // namespace speech

#pragma once

#include <QString>
#include <QStringList>

#include <functional>
#include <memory>

namespace speech {

// A microphone as 16 kHz mono float samples (miniaudio converts whatever the device gives).
// `onSamples` runs on miniaudio's audio thread: copy and return quickly.
class AudioCapture
{
public:
    using Callback = std::function<void(const float *samples, size_t count)>;
    AudioCapture();
    ~AudioCapture();
    // `microphone`: a name from microphones(); empty or not found: the system's default.
    bool start(const QString &microphone, Callback onSamples, QString *error);
    void stop();
    bool isRunning() const;
    QString deviceName() const;
    // The names of the recording devices; the default one first.
    static QStringList microphones(QString *error = nullptr);

private:
    struct Device;
    std::unique_ptr<Device> m_device;
};

} // namespace speech

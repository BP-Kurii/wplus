#include "AudioCapture.h"

// Only capture is needed: leave out decoding, encoding, the engine and its node graph.
#define MA_NO_DECODING
#define MA_NO_ENCODING
#define MA_NO_GENERATION
#define MA_NO_ENGINE
#define MA_NO_NODE_GRAPH
#define MA_NO_RESOURCE_MANAGER
#define MINIAUDIO_IMPLEMENTATION
#include "../third_party/miniaudio/miniaudio.h"

namespace speech {

struct AudioCapture::Device
{
    ma_context context{};
    bool hasContext = false;
    ma_device device{};
    bool initialized = false;
    Callback callback;

    ~Device()
    {
        if (initialized)
            ma_device_uninit(&device); // stops it and waits for the callback to return
        if (hasContext)
            ma_context_uninit(&context);
    }
};

namespace {

void onData(ma_device *device, void *, const void *input, ma_uint32 frames)
{
    auto *self = static_cast<AudioCapture::Callback *>(device->pUserData);
    if (self && *self && input)
        (*self)(static_cast<const float *>(input), frames);
}

} // namespace

AudioCapture::AudioCapture() = default;

AudioCapture::~AudioCapture()
{
    stop();
}

QStringList AudioCapture::microphones(QString *error)
{
    ma_context context;
    if (ma_context_init(nullptr, 0, nullptr, &context) != MA_SUCCESS) {
        if (error)
            *error = QStringLiteral("no audio system found");
        return {};
    }
    QStringList names;
    ma_device_info *capture = nullptr;
    ma_uint32 count = 0;
    if (ma_context_get_devices(&context, nullptr, nullptr, &capture, &count) == MA_SUCCESS) {
        for (ma_uint32 i = 0; i < count; ++i) {
            const QString name = QString::fromUtf8(capture[i].name);
            if (capture[i].isDefault)
                names.prepend(name);
            else
                names << name;
        }
    }
    ma_context_uninit(&context);
    names.removeDuplicates();
    return names;
}

bool AudioCapture::start(const QString &microphone, Callback onSamples, QString *error)
{
    stop();
    m_device = std::make_unique<Device>();
    m_device->callback = std::move(onSamples);
    ma_device_config config = ma_device_config_init(ma_device_type_capture);
    // A chosen microphone by its name (ids differ between runs on some systems).
    ma_device_id chosen{};
    bool found = false;
    if (!microphone.isEmpty() && ma_context_init(nullptr, 0, nullptr, &m_device->context) == MA_SUCCESS) {
        m_device->hasContext = true;
        ma_device_info *capture = nullptr;
        ma_uint32 count = 0;
        if (ma_context_get_devices(&m_device->context, nullptr, nullptr, &capture, &count) == MA_SUCCESS) {
            for (ma_uint32 i = 0; i < count && !found; ++i) {
                if (QString::fromUtf8(capture[i].name) == microphone) {
                    chosen = capture[i].id;
                    found = true;
                }
            }
        }
    }
    if (found)
        config.capture.pDeviceID = &chosen;
    config.capture.format = ma_format_f32;
    config.capture.channels = 1;
    config.sampleRate = 16000;
    config.dataCallback = onData;
    config.pUserData = &m_device->callback;
    if (ma_device_init(m_device->hasContext ? &m_device->context : nullptr, &config, &m_device->device) != MA_SUCCESS) {
        if (error)
            *error = QStringLiteral("no microphone found");
        m_device.reset();
        return false;
    }
    m_device->initialized = true;
    if (ma_device_start(&m_device->device) != MA_SUCCESS) {
        if (error)
            *error = QStringLiteral("the microphone could not be started");
        stop();
        return false;
    }
    return true;
}

void AudioCapture::stop()
{
    m_device.reset();
}

bool AudioCapture::isRunning() const
{
    return m_device && m_device->initialized && ma_device_is_started(&m_device->device);
}

QString AudioCapture::deviceName() const
{
    if (!m_device || !m_device->initialized)
        return {};
    char name[256] = {};
    ma_device_get_name(&m_device->device, ma_device_type_capture, name, sizeof(name), nullptr);
    return QString::fromUtf8(name);
}

} // namespace speech

#include "WhisperRecognizer.h"

#include <QDir>
#include <QFileInfo>
#include <QMutex>
#include <QThread>

#include <ggml-backend.h>
#include <whisper.h>

#include <algorithm>

namespace speech {

namespace {

// Quiet: whisper.cpp and ggml log every step to stderr otherwise.
void silentLog(ggml_log_level, const char *, void *) {}

} // namespace

void WhisperRecognizer::loadBackends(const QString &folder)
{
    static QMutex mutex;
    static bool loaded = false;
    const QMutexLocker locker(&mutex);
    if (loaded)
        return;
    loaded = true;
    whisper_log_set(silentLog, nullptr);
    ggml_log_set(silentLog, nullptr);
    // The CPU variants and GPU backends (ggml-cpu-*.dll, ggml-cuda.dll, ggml-vulkan.dll): a
    // backend whose driver or runtime is missing fails to load and is skipped.
    ggml_backend_load_all_from_path(QDir::toNativeSeparators(folder).toUtf8().constData());
}

QStringList WhisperRecognizer::devices(const QString &backendFolder)
{
    loadBackends(backendFolder);
    QStringList list;
    for (size_t i = 0; i < ggml_backend_dev_count(); ++i) {
        ggml_backend_dev_t device = ggml_backend_dev_get(i);
        list << QStringLiteral("%1 (%2)").arg(QString::fromUtf8(ggml_backend_dev_name(device)),
                                               QString::fromUtf8(ggml_backend_dev_description(device)).trimmed());
    }
    return list;
}

std::unique_ptr<WhisperRecognizer> WhisperRecognizer::create(const Options &options, const QString &backendFolder, QString *error)
{
    loadBackends(backendFolder);
    if (options.modelFile.isEmpty() || !QFileInfo::exists(options.modelFile)) {
        if (error)
            *error = QStringLiteral("model file not found: %1").arg(QDir::toNativeSeparators(options.modelFile));
        return nullptr;
    }
    whisper_context_params params = whisper_context_default_params();
    params.use_gpu = options.useGpu;
    params.flash_attn = options.flashAttention < 0 ? options.useGpu : options.flashAttention > 0;
    std::unique_ptr<WhisperRecognizer> recognizer(new WhisperRecognizer);
    recognizer->m_options = options;
    recognizer->m_context = whisper_init_from_file_with_params(QDir::toNativeSeparators(options.modelFile).toUtf8().constData(), params);
    if (!recognizer->m_context) {
        if (error)
            *error = QStringLiteral("the model could not be loaded: %1").arg(QDir::toNativeSeparators(options.modelFile));
        return nullptr;
    }
    // The device it runs on: the first GPU when allowed, else the CPU.
    recognizer->m_device = QStringLiteral("CPU");
    if (options.useGpu) {
        for (size_t i = 0; i < ggml_backend_dev_count(); ++i) {
            ggml_backend_dev_t device = ggml_backend_dev_get(i);
            const auto type = ggml_backend_dev_type(device);
            if (type == GGML_BACKEND_DEVICE_TYPE_GPU || type == GGML_BACKEND_DEVICE_TYPE_IGPU) {
                recognizer->m_device = QString::fromUtf8(ggml_backend_dev_description(device)).trimmed();
                break;
            }
        }
    }
    return recognizer;
}

WhisperRecognizer::~WhisperRecognizer()
{
    if (m_context)
        whisper_free(m_context);
}

QString WhisperRecognizer::recognize(const std::vector<float> &samples, const QString &prompt)
{
    if (!m_context || samples.empty())
        return {};
    whisper_full_params params = whisper_full_default_params(WHISPER_SAMPLING_GREEDY);
    params.n_threads = m_options.threads > 0 ? m_options.threads : std::clamp(QThread::idealThreadCount(), 1, 8);
    const QByteArray language = m_options.language.toLatin1();
    params.language = language.constData();
    params.detect_language = false;
    params.translate = false;
    params.no_timestamps = true;
    params.no_context = true;
    params.single_segment = false;
    params.print_progress = false;
    params.print_realtime = false;
    params.print_special = false;
    params.print_timestamps = false;
    params.suppress_nst = true; // no "(music)" and the like
    const QByteArray initial = prompt.right(220).toUtf8();
    params.initial_prompt = initial.isEmpty() ? nullptr : initial.constData();
    if (m_options.shortContext) {
        // 50 encoder frames per second of audio (1500 are Whisper's 30 s), with 2 s to spare, at
        // least 512 (about 10 s): with less, Whisper repeated a short German sentence 2-3 times
        // when the text before was given, and its fallbacks took 11 s (real recordings,
        // 2026-11-30). With 512 all were right, 0.6-0.8 s each on the laptop's CPU (Small).
        const int seconds = int(samples.size() / 16000) + 2;
        params.audio_ctx = std::min(1500, std::max(512, seconds * 50));
    }
    if (whisper_full(m_context, params, samples.data(), int(samples.size())) != 0)
        return {};
    QString text;
    for (int i = 0; i < whisper_full_n_segments(m_context); ++i)
        text += QString::fromUtf8(whisper_full_get_segment_text(m_context, i));
    return text.trimmed();
}

} // namespace speech

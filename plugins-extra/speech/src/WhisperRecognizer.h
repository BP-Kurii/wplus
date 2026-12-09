#pragma once

#include "Recognizer.h"

#include <memory>

struct whisper_context;

namespace speech {

// whisper.cpp (MIT): sets punctuation and capitals itself. The compute backends (CPU variants,
// CUDA, Vulkan) are libraries in `backendFolder`, loaded once; a GPU is used when one of them
// finds a device and `useGpu` is set.
class WhisperRecognizer : public Recognizer
{
public:
    struct Options
    {
        QString modelFile;
        QString language = QStringLiteral("de"); // "de", "en", "auto"
        bool useGpu = true;
        int threads = 0; // 0: up to 8, by the CPU
        // Flash attention, also on the CPU (faster); -1: only on a graphics card.
        int flashAttention = -1;
        // The encoder looks at as much audio as the utterance has instead of 30 s (Whisper's
        // window): much faster for short sentences, a little less exact.
        bool shortContext = false;
    };
    // nullptr and `error` when the model cannot be loaded.
    static std::unique_ptr<WhisperRecognizer> create(const Options &options, const QString &backendFolder, QString *error);
    ~WhisperRecognizer() override;

    QString recognize(const std::vector<float> &samples, const QString &prompt) override;
    QString device() const override { return m_device; }

    // The compute devices the backends in `backendFolder` find ("CPU", "CUDA0 NVIDIA ...").
    static QStringList devices(const QString &backendFolder);

private:
    WhisperRecognizer() = default;
    static void loadBackends(const QString &folder);

    whisper_context *m_context = nullptr;
    Options m_options;
    QString m_device;
};

} // namespace speech

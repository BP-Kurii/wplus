#include "Models.h"

#include <QDir>
#include <QFileInfo>

namespace speech {

namespace {

QString whisperUrl(const char *file)
{
    return QStringLiteral("https://huggingface.co/ggerganov/whisper.cpp/resolve/main/%1").arg(QLatin1String(file));
}

} // namespace

const std::vector<ModelInfo> &Models::all()
{
    // Whisper models (MIT, OpenAI; converted by the whisper.cpp project). Larger ones set
    // punctuation and German words much better; "turbo q5" is the best for its size.
    static const std::vector<ModelInfo> models{
        {QStringLiteral("whisper-tiny"), QStringLiteral("whisper"), QStringLiteral("Whisper Tiny"), QStringLiteral("ggml-tiny.bin"),
         whisperUrl("ggml-tiny.bin"), 77'700'000LL, QStringLiteral("fast, for commands; weak punctuation")},
        {QStringLiteral("whisper-base"), QStringLiteral("whisper"), QStringLiteral("Whisper Base"), QStringLiteral("ggml-base.bin"),
         whisperUrl("ggml-base.bin"), 147'900'000LL, QStringLiteral("fast; fair German")},
        {QStringLiteral("whisper-small"), QStringLiteral("whisper"), QStringLiteral("Whisper Small"), QStringLiteral("ggml-small.bin"),
         whisperUrl("ggml-small.bin"), 487'600'000LL, QStringLiteral("good German and punctuation; a few seconds per sentence on the CPU")},
        {QStringLiteral("whisper-turbo-q5"), QStringLiteral("whisper"), QStringLiteral("Whisper Large v3 Turbo (q5)"),
         QStringLiteral("ggml-large-v3-turbo-q5_0.bin"), whisperUrl("ggml-large-v3-turbo-q5_0.bin"), 574'000'000LL,
         QStringLiteral("very good German and punctuation; best with a GPU")},
        {QStringLiteral("whisper-medium"), QStringLiteral("whisper"), QStringLiteral("Whisper Medium"), QStringLiteral("ggml-medium.bin"),
         whisperUrl("ggml-medium.bin"), 1'533'000'000LL, QStringLiteral("very good; slow without a GPU")},
    };
    return models;
}

const ModelInfo *Models::find(const QString &id)
{
    for (const ModelInfo &model : all())
        if (model.id == id)
            return &model;
    return nullptr;
}

QString Models::folder(const QString &dataDirectory)
{
    return dataDirectory + QStringLiteral("/speech/models");
}

QString Models::path(const QString &dataDirectory, const ModelInfo &model)
{
    return QDir(folder(dataDirectory)).filePath(model.file);
}

bool Models::isInstalled(const QString &dataDirectory, const ModelInfo &model)
{
    return QFileInfo(path(dataDirectory, model)).size() > 1'000'000;
}

} // namespace speech

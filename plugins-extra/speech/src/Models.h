#pragma once

#include <QString>

#include <vector>

namespace speech {

// The speech models the plugin offers to download (stored in <w+ data>/speech/models).
struct ModelInfo
{
    QString id;      // e.g. "whisper-small"
    QString engine;  // "whisper" or "vosk"
    QString name;    // shown: "Small (466 MB)"
    QString file;    // the file name in the models folder
    QString url;
    qint64 size = 0; // bytes, about
    QString note;    // e.g. "good German, needs a fast CPU or a GPU"
};

class Models
{
public:
    static const std::vector<ModelInfo> &all();
    static const ModelInfo *find(const QString &id);
    // <data>/speech/models
    static QString folder(const QString &dataDirectory);
    static QString path(const QString &dataDirectory, const ModelInfo &model);
    static bool isInstalled(const QString &dataDirectory, const ModelInfo &model);
};

} // namespace speech

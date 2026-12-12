#pragma once

#include "editor/wplus_editor_export.h"

#include <QHash>
#include <QImage>
#include <QObject>
#include <QString>

#include <list>

namespace wplus {

// Images shown in the text (Markdown), shared by all editors. Files load on a
// worker thread, so a slow disk or a huge image never blocks typing; loaded() tells the
// editors to repaint. Large images are scaled down while loading, and the least recently
// used ones are dropped beyond a memory budget. Only local files are loaded: w+ does not
// fetch anything from the network to show a document.
class WPLUS_EDITOR_EXPORT ImageCache : public QObject
{
    Q_OBJECT

public:
    static ImageCache &instance();

    enum class State { Loading, Ready, Failed };
    struct Entry
    {
        State state = State::Loading;
        QImage image;
        QSize naturalSize; // the file's own size (the image may be scaled down)
    };
    // The image for an absolute file path; starts loading it the first time.
    const Entry &lookup(const QString &path);
    // Forgets an image (e.g. the file changed), so the next lookup loads it again.
    void forget(const QString &path);
    // Whether an image is still being loaded (printing waits for them).
    bool isLoading() const;

    static constexpr int kMaxSide = 2048;                  // larger images are scaled down
    static constexpr qint64 kBudgetBytes = 256 * 1024 * 1024;

    // An SVG without its references to other files: Qt's SVG reader loads <image href="...">
    // by itself, so a picture from elsewhere could make w+ read \\server\x.png (the Windows
    // sign-in goes to that server) or any local file. Only references inside the file (#id)
    // and embedded pictures (data:, but no SVG in an SVG) stay. Scripts are never run by Qt.
    static QByteArray withoutExternalReferences(const QByteArray &svg);

signals:
    void loaded(const QString &path);

private:
    explicit ImageCache(QObject *parent = nullptr);
    void finished(const QString &path, const QImage &image, QSize naturalSize);
    void trim();

    QHash<QString, Entry> m_entries;
    std::list<QString> m_recent; // most recently used first
    qint64 m_bytes = 0;
};

} // namespace wplus

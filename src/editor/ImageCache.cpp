#include "ImageCache.h"

#include <QCoreApplication>
#include <QImageReader>
#include <QPointer>
#include <QThreadPool>

#include <algorithm>

namespace wplus {

ImageCache &ImageCache::instance()
{
    static ImageCache *cache = new ImageCache(QCoreApplication::instance());
    return *cache;
}

ImageCache::ImageCache(QObject *parent)
    : QObject(parent)
{
}

const ImageCache::Entry &ImageCache::lookup(const QString &path)
{
    auto it = m_entries.find(path);
    if (it != m_entries.end()) {
        if (it->state == State::Ready) {
            m_recent.remove(path);
            m_recent.push_front(path);
        }
        return *it;
    }
    it = m_entries.insert(path, Entry{});
    QPointer<ImageCache> self(this);
    QThreadPool::globalInstance()->start([self, path] {
        QImageReader reader(path);
        reader.setAutoTransform(true);
        const QSize natural = reader.size();
        if (natural.isValid() && std::max(natural.width(), natural.height()) > kMaxSide)
            reader.setScaledSize(natural.scaled(kMaxSide, kMaxSide, Qt::KeepAspectRatio));
        QImage image = reader.read();
        if (!image.isNull())
            image = image.convertToFormat(QImage::Format_ARGB32_Premultiplied);
        const QSize size = natural.isValid() ? natural : image.size();
        if (self)
            QMetaObject::invokeMethod(self, [self, path, image, size] {
                if (self)
                    self->finished(path, image, size);
            }, Qt::QueuedConnection);
    });
    return *it;
}

bool ImageCache::isLoading() const
{
    for (const Entry &entry : m_entries)
        if (entry.state == State::Loading)
            return true;
    return false;
}

void ImageCache::forget(const QString &path)
{
    const auto it = m_entries.find(path);
    if (it == m_entries.end() || it->state == State::Loading)
        return;
    m_bytes -= it->image.sizeInBytes();
    m_recent.remove(path);
    m_entries.erase(it);
}

void ImageCache::finished(const QString &path, const QImage &image, QSize naturalSize)
{
    const auto it = m_entries.find(path);
    if (it == m_entries.end())
        return;
    if (image.isNull()) {
        it->state = State::Failed;
    } else {
        it->state = State::Ready;
        it->image = image;
        it->naturalSize = naturalSize;
        m_bytes += image.sizeInBytes();
        m_recent.push_front(path);
        trim();
    }
    emit loaded(path);
}

void ImageCache::trim()
{
    while (m_bytes > kBudgetBytes && m_recent.size() > 1) {
        const QString oldest = m_recent.back();
        m_recent.pop_back();
        const auto it = m_entries.find(oldest);
        if (it != m_entries.end()) {
            m_bytes -= it->image.sizeInBytes();
            m_entries.erase(it); // looked up again when it scrolls into view
        }
    }
}

} // namespace wplus

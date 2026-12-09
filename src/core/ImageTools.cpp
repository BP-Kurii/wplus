#include "core/ImageTools.h"

#include <QFileInfo>

#include <algorithm>
#include <cstdlib>

namespace wplus {

namespace {

bool startsWith(const QByteArray &head, const char *magic, qsizetype at = 0)
{
    const qsizetype length = qsizetype(qstrlen(magic));
    return head.size() >= at + length && head.mid(at, length) == QByteArray::fromRawData(magic, length);
}

// For signatures with zero bytes.
bool startsWith(const QByteArray &head, const QByteArray &magic)
{
    return head.startsWith(magic);
}

quint32 le32(const QByteArray &head, qsizetype at)
{
    const auto *p = reinterpret_cast<const uchar *>(head.constData()) + at;
    return quint32(p[0]) | quint32(p[1]) << 8 | quint32(p[2]) << 16 | quint32(p[3]) << 24;
}

quint16 le16(const QByteArray &head, qsizetype at)
{
    const auto *p = reinterpret_cast<const uchar *>(head.constData()) + at;
    return quint16(p[0] | p[1] << 8);
}

// "BM" alone is too common in text: the header sizes must make sense.
bool looksLikeBmp(const QByteArray &head)
{
    if (head.size() < 30 || !startsWith(head, "BM"))
        return false;
    const quint32 dib = le32(head, 14);
    const quint16 planes = le16(head, 26);
    return (dib == 12 || dib == 40 || dib == 52 || dib == 56 || dib == 64 || dib == 108 || dib == 124) && planes == 1
           && le32(head, 10) < 1u << 28;
}

// ICO/CUR: reserved 0, type 1 or 2, a sensible count, the first entry's reserved byte 0.
bool looksLikeIcon(const QByteArray &head)
{
    if (head.size() < 22 || le16(head, 0) != 0)
        return false;
    const quint16 type = le16(head, 2);
    const quint16 count = le16(head, 4);
    return (type == 1 || type == 2) && count >= 1 && count <= 256 && uchar(head[9]) == 0;
}

} // namespace

MediaKind detectMedia(const QByteArray &head, const QString &fileName)
{
    const QString suffix = QFileInfo(fileName).suffix().toLower();
    if (startsWith(head, "\x89PNG\r\n\x1a\n") || startsWith(head, "\xff\xd8\xff") || startsWith(head, "GIF87a")
        || startsWith(head, "GIF89a") || (startsWith(head, "RIFF") && startsWith(head, "WEBP", 8))
        || startsWith(head, "II*\0") || startsWith(head, "MM\0*") || startsWith(head, "8BPS") || startsWith(head, "qoif")
        || looksLikeBmp(head) || looksLikeIcon(head))
        return MediaKind::Image;
    // Netpbm: P1..P7 followed by white space.
    if (head.size() >= 3 && head[0] == 'P' && head[1] >= '1' && head[1] <= '7' && QByteArrayView(" \t\r\n").contains(head[2]))
        return MediaKind::Image;
    // ISO base media: HEIF/AVIF pictures, MP4/MOV videos.
    if (startsWith(head, "ftyp", 4)) {
        const QByteArray brand = head.mid(8, 4);
        static const QByteArrayList pictures{"heic", "heix", "hevc", "heim", "heis", "mif1", "msf1", "avif", "avis"};
        return pictures.contains(brand) ? MediaKind::Image : MediaKind::Video;
    }
    if (startsWith(head, "\x1a\x45\xdf\xa3") || (startsWith(head, "RIFF") && startsWith(head, "AVI ", 8))
        || startsWith(head, "OggS") || startsWith(head, "FLV"))
        return MediaKind::Video;
    // MPEG program stream / video, ASF (WMV), MPEG transport stream (sync byte every 188 bytes;
    // M2TS: 192 with a 4-byte time code first).
    if (startsWith(head, QByteArray("\0\0\x01\xba", 4)) || startsWith(head, QByteArray("\0\0\x01\xb3", 4))
        || startsWith(head, QByteArray("\x30\x26\xb2\x75\x8e\x66\xcf\x11", 8)))
        return MediaKind::Video;
    const auto syncEvery = [&head](int first, int stride) {
        if (head.size() < first + 2 * stride + 1)
            return false;
        for (int at = first; at + 1 <= head.size() && at < first + 5 * stride; at += stride)
            if (head[at] != 0x47)
                return false;
        return true;
    };
    if (syncEvery(0, 188) || syncEvery(4, 192))
        return MediaKind::Video;
    // SVG: XML with an <svg element near the start.
    if (suffix == QLatin1String("svg") || suffix == QLatin1String("svgz"))
        return MediaKind::Image;
    if (head.left(1024).contains("<svg") && (head.startsWith("<?xml") || head.trimmed().startsWith("<svg")))
        return MediaKind::Image;
    // No signature: by the name only.
    if (suffix == QLatin1String("tga") || suffix == QLatin1String("eps"))
        return MediaKind::Image;
    static const QStringList videos{QStringLiteral("mp4"), QStringLiteral("m4v"), QStringLiteral("mov"), QStringLiteral("mkv"),
                                    QStringLiteral("webm"), QStringLiteral("avi"), QStringLiteral("wmv"), QStringLiteral("mpg"),
                                    QStringLiteral("mpeg"), QStringLiteral("ts"), QStringLiteral("m2ts")};
    if (videos.contains(suffix) && !head.isEmpty() && !head.left(64).contains('\n'))
        return MediaKind::Video;
    return MediaKind::None;
}

PixelDifference comparePixels(const Pixels &a, const Pixels &b)
{
    PixelDifference result;
    const int width = std::max(a.width, b.width);
    const int height = std::max(a.height, b.height);
    if (width <= 0 || height <= 0)
        return result;
    result.gray = {width, height, QByteArray(qsizetype(width) * height * 4, '\0')};
    result.marks = {width, height, QByteArray(qsizetype(width) * height * 4, '\0')};
    result.total = qint64(width) * height;
    uchar *gray = reinterpret_cast<uchar *>(result.gray.data.data());
    uchar *marks = reinterpret_cast<uchar *>(result.marks.data.data());
    for (int y = 0; y < height; ++y) {
        const uchar *rowA = y < a.height ? a.row(y) : nullptr;
        const uchar *rowB = y < b.height ? b.row(y) : nullptr;
        for (int x = 0; x < width; ++x) {
            const bool inA = rowA && x < a.width;
            const bool inB = rowB && x < b.width;
            int difference = 255;
            if (inA && inB) {
                const uchar *pa = rowA + x * 4;
                const uchar *pb = rowB + x * 4;
                difference = std::max({std::abs(pa[0] - pb[0]), std::abs(pa[1] - pb[1]), std::abs(pa[2] - pb[2]),
                                       std::abs(pa[3] - pb[3])});
            }
            uchar *g = gray + (qsizetype(y) * width + x) * 4;
            g[0] = g[1] = g[2] = uchar(difference);
            g[3] = 255;
            if (difference > 0) {
                ++result.different;
                result.largest = std::max(result.largest, difference);
                uchar *m = marks + (qsizetype(y) * width + x) * 4;
                m[0] = 0;   // B
                m[1] = 0;   // G
                m[2] = 255; // R
                m[3] = 255;
            }
        }
    }
    return result;
}

} // namespace wplus

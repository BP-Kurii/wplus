#pragma once

#include "core/wplus_core_export.h"

#include <QByteArray>
#include <QString>

namespace wplus {

// Pictures for the graphic view: what a file is, judged by its content (the extension
// only where a format has no signature: TGA, SVG without a header, videos), and the difference
// of two pictures for the image comparison. QtCore only; the view itself is in src/imageview.
enum class MediaKind { None, Image, Video };

// The first bytes (a few KB) and the file name.
WPLUS_CORE_EXPORT MediaKind detectMedia(const QByteArray &head, const QString &fileName);

// 8-bit BGRA, premultiplied (QImage::Format_ARGB32_Premultiplied, LoupeMediaBox's Image), rows
// of width * 4 bytes.
struct Pixels
{
    int width = 0;
    int height = 0;
    QByteArray data;
    bool isNull() const { return width <= 0 || height <= 0; }
    const uchar *row(int y) const { return reinterpret_cast<const uchar *>(data.constData()) + qsizetype(y) * width * 4; }
};

// Two pictures compared pixel by pixel, aligned at the top left; the result covers the larger
// size of both. A pixel only one picture has counts as different (255).
struct PixelDifference
{
    Pixels gray;         // how much each pixel differs, 0..255: the largest difference of B, G, R, A
    Pixels marks;        // differing pixels red (opaque), equal ones transparent
    qint64 different = 0;
    qint64 total = 0;
    int largest = 0;     // the largest difference found
};
WPLUS_CORE_EXPORT PixelDifference comparePixels(const Pixels &a, const Pixels &b);

} // namespace wplus

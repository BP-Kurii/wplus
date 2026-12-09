#include "ThemedIcons.h"

#include <QFile>
#include <QImage>
#include <QPainter>
#include <QPixmap>

#include <cmath>

namespace wplus {

namespace {

// Relative luminance (0 = black, 1 = white).
double luminance(const QColor &color)
{
    return 0.2126 * color.redF() + 0.7152 * color.greenF() + 0.0722 * color.blueF();
}

} // namespace

bool needsTint(const QIcon &icon, const QPalette &palette)
{
    if (icon.isNull())
        return false;
    const QImage image = icon.pixmap(16, 16).toImage().convertToFormat(QImage::Format_ARGB32);
    double light = 0;
    double saturation = 0;
    int pixels = 0;
    for (int y = 0; y < image.height(); ++y) {
        for (int x = 0; x < image.width(); ++x) {
            const QColor color = QColor::fromRgba(image.pixel(x, y));
            if (color.alpha() < 128)
                continue;
            light += luminance(color);
            saturation += color.hslSaturationF() * (1.0 - std::abs(2 * color.lightnessF() - 1)); // chroma
            ++pixels;
        }
    }
    if (pixels == 0)
        return false;
    light /= pixels;
    saturation /= pixels;
    // Single-colored (grey/black) and too close to the background.
    const double background = luminance(palette.color(QPalette::Window));
    return saturation < 0.12 && std::abs(light - background) < 0.4;
}

QIcon readableIcon(const QIcon &icon, const QPalette &palette)
{
    if (!needsTint(icon, palette))
        return icon;
    const QColor text = palette.color(QPalette::WindowText);
    QList<QSize> sizes = icon.availableSizes();
    if (sizes.isEmpty())
        sizes = {QSize(16, 16), QSize(24, 24), QSize(32, 32)};
    QIcon tinted;
    for (const QSize &size : sizes) {
        QPixmap pixmap = icon.pixmap(size);
        QPainter painter(&pixmap);
        painter.setCompositionMode(QPainter::CompositionMode_SourceIn); // keeps the shape (alpha)
        painter.fillRect(pixmap.rect(), text);
        painter.end();
        tinted.addPixmap(pixmap);
    }
    return tinted;
}

QIcon themedIcon(const QString &name, const QPalette &palette)
{
    return readableIcon(QIcon::fromTheme(name), palette);
}

QIcon applicationIcon()
{
    QIcon icon;
    for (int size : {16, 24, 32, 48, 64, 128, 256}) {
        const QString path = QStringLiteral(":/app/wplus-%1.png").arg(size);
        if (QFile::exists(path))
            icon.addFile(path, QSize(size, size));
    }
    return icon;
}

} // namespace wplus

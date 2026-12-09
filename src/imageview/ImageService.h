#pragma once

// The graphic view: what the library wplus_imageview offers. The window loads it with
// QLibrary the first time a picture is shown (wplus_image_service), so it costs nothing while w+
// starts and w+ works without it. The views are LoupeMediaBox widgets; this header knows only Qt.
// No Q_OBJECT: the host learns of changes through the std::function members. Context menus: the
// views pass right clicks the library did not use (removing a marker) on to the host
// (QWidget::customContextMenuRequested with Qt::CustomContextMenu).

#include <QByteArray>
#include <QColor>
#include <QImage>
#include <QPoint>
#include <QPointF>
#include <QSize>
#include <QString>
#include <QWidget>

#include <functional>

namespace wplus {

// How pictures are shown: the user's settings (Preferences > View > Graphic View, the image
// toolbar), the same for every view.
struct ImageOptions
{
    // Auto: smooth below 100 %, sharp-edged upscaling above (or hard pixels without
    // enhancedUpscaling). Smooth: always bilinear. Pixels: hard pixels at every zoom (pixel-exact work).
    enum class Smoothing { Auto, Smooth, Pixels };
    // Below 100 %: fast (mipmaps), blended (no jump between levels), sharp (Lanczos, slower).
    enum class Reduction { Fast, Blended, Sharp };
    enum class Minimap { Off, WhenZoomed, Always };
    enum class Corner { TopLeft, TopRight, BottomLeft, BottomRight };
    enum class MarkerStyle { Crosshair, Cross, Circle, Dot };

    Smoothing smoothing = Smoothing::Auto;
    bool enhancedUpscaling = true;
    Reduction reduction = Reduction::Fast;
    Minimap minimap = Minimap::WhenZoomed;
    Corner minimapCorner = Corner::TopRight;
    int minimapSize = 200;     // longest side, logical pixels
    bool checkerboard = true;  // behind transparent pixels, else white
    MarkerStyle markerStyle = MarkerStyle::Crosshair;
    bool numberedMarkers = true;
    bool markerColorSequence = false; // each marker in its own color, else all yellow
    bool doubleClickFits = true;
    bool hardwareDecoding = false;    // videos decoded by the graphics card where possible
};

// Adjustments of the picture shown (Image > Adjust Picture): only the view changes, never the
// document's bytes; pixelAt() and picture() stay the unadjusted pixels. Ranges as LoupeMediaBox's.
// "Show the original" (enabled = false) shows it unturned too.
struct ImageAdjustments
{
    bool enabled = true;       // false: the original picture (the values stay)
    double brightness = 0.0;   // -1 .. 1
    double contrast = 1.0;     // 0 .. 4
    double gamma = 1.0;        // 0.1 .. 10
    double saturation = 1.0;   // 0 .. 4
    double hue = 0.0;          // degrees, -180 .. 180
    double shadows = 0.0;      // 0 .. 1: dark areas lifted
    double highlights = 0.0;   // 0 .. 1: bright areas held back
    double sharpen = 0.0;      // 0 .. 5
    double sharpenRadius = 1.0; // 0.3 .. 10 pixels
    double denoise = 0.0;      // 0 .. 30 (spatial, luma and chroma)
    double deblock = 0.0;      // 0 .. 1: 8x8 compression blocks
    double dering = 0.0;       // 0 .. 1: ripples next to edges
    double deband = 0.0;       // 0 .. 1: steps in gradients
    bool threshold = false;    // black and white by brightness
    double thresholdLevel = 0.5;
    // Orientation: turned clockwise (0, 90, 180, 270), mirrored (before turning). Positions
    // (pointerMoved, pixelAt) stay those of the file's picture.
    int rotation = 0;
    bool flipHorizontal = false;
    bool flipVertical = false;

    bool operator==(const ImageAdjustments &) const = default;
};

// A picture (or a video) of one document.
class ImageView : public QWidget
{
public:
    using QWidget::QWidget;

    // Shows the picture decoded from `bytes` (`fileName` helps where the content has no
    // signature: SVG, TGA). The second and later calls replace the picture in place: zoom,
    // position and markers stay (the bytes were edited). False and `error` if it can't be decoded;
    // the last picture stays then.
    virtual bool showBytes(const QByteArray &bytes, const QString &fileName, QString *error) = 0;
    // A file read by the library itself (videos through FFmpeg, if installed).
    virtual bool showFile(const QString &path, QString *error) = 0;
    virtual QSize contentSize() const = 0;
    // The color of a pixel of the picture shown (invalid outside it).
    virtual QColor pixelAt(QPoint pixel) const = 0;

    virtual void zoomFit() = 0;
    virtual void zoomOriginal() = 0;
    virtual void zoomIn() = 0;
    virtual void zoomOut() = 0;
    // Marker mode: a left click places a marker, a right click removes the nearest one. Outside it
    // Ctrl+click does the same.
    virtual void setMarkerMode(bool on) = 0;
    virtual bool markerMode() const = 0;
    virtual void clearMarkers() = 0;
    virtual int markerCount() const = 0;

    // The pixel under the mouse (image coordinates), its color, and whether it is inside the picture.
    std::function<void(QPoint pixel, QColor color, bool inside)> pointerMoved;
    std::function<void()> markersChanged;

    virtual void setOptions(const ImageOptions &options) = 0;
    // The view completely covered (centered), and a zoom factor (1.0 = 100 %) centered on the picture.
    virtual void zoomFill() = 0;
    virtual void zoomTo(double factor) = 0;
    virtual double zoomFactor() const = 0;
    virtual void setAdjustments(const ImageAdjustments &adjustments) = 0;
    virtual ImageAdjustments adjustments() const = 0;
    // A position in the view's picture (turned/mirrored as shown) as the pixel of the file's picture.
    virtual QPoint toPicturePixel(QPointF shown) const = 0;
    // The picture shown (straight alpha), null without one.
    virtual QImage picture() const = 0;
};

// Two pictures compared: on layers of one view (the second above the first with an opacity), or
// side by side in linked views (zoom, position and markers follow each other). Two more layers
// show the difference: a gray picture (0 equal ... 255) and the differing pixels in red.
class ImageCompareView : public QWidget
{
public:
    using QWidget::QWidget;

    enum class Mode { Layers, Parallel };
    enum class Overlay { Difference, Pixels };
    struct Stats
    {
        qint64 different = 0;
        qint64 total = 0;
        int largest = 0;
        QSize left, right;
    };

    // Replaces the pictures (zoom, position and markers stay); false and `error` if one can't be decoded.
    virtual bool setPictures(const QByteArray &left, const QString &leftName, const QByteArray &right,
                             const QString &rightName, QString *error) = 0;
    virtual void setMode(Mode mode) = 0;
    virtual Mode mode() const = 0;
    // The second picture's opacity in the layer mode, 0..1.
    virtual void setTopOpacity(double opacity) = 0;
    virtual double topOpacity() const = 0;
    virtual void setOverlayVisible(Overlay overlay, bool visible) = 0;
    virtual bool overlayVisible(Overlay overlay) const = 0;
    virtual Stats stats() const = 0;

    virtual void zoomFit() = 0;
    virtual void zoomOriginal() = 0;
    virtual void setMarkerMode(bool on) = 0;
    virtual bool markerMode() const = 0;
    virtual void clearMarkers() = 0;

    std::function<void(QPoint pixel, bool inside)> pointerMoved;

    virtual void setOptions(const ImageOptions &options) = 0;
    virtual void zoomFill() = 0;
    virtual void zoomTo(double factor) = 0;
};

class ImageService
{
public:
    virtual ~ImageService() = default;
    virtual ImageView *createView(QWidget *parent) = 0;
    virtual ImageCompareView *createCompare(QWidget *parent) = 0;
};

} // namespace wplus

// The library's entry point (the service lives as long as the process).
using WplusImageServiceFactory = wplus::ImageService *(*)();

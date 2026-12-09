// The graphic view on top of LoupeMediaBox: a document's picture, and two pictures
// compared on layers or in linked views. Loaded by the window through wplus_image_service().
#include "imageview/ImageService.h"
#include "imageview/wplus_imageview_export.h"

#include "core/ImageTools.h"

#include <lmb/loupe_media_box.h>
#include <lmb/qt/loupe_media_box_widget.h>

#include <QFileInfo>
#include <QHBoxLayout>
#include <QSplitter>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <string>
#include <vector>

namespace wplus {

namespace {

using Box = lmb::qt::LoupeMediaBoxWidget;

// The box's look in w+: markers on (Ctrl+click places, Ctrl+right click removes the nearest),
// the panel only for media.
void prepareBox(Box *box)
{
    box->setMarkersEnabled(true);
    box->setFocusPolicy(Qt::StrongFocus);
}

// A zoom factor with the picture's center in the middle of the view.
void zoomCentered(Box *box, double factor)
{
    lmb::LoupeMediaBox &core = box->box();
    core.zoom.zoomTo(factor);
    if (core.layers.count() > 0) {
        const lmb::Image &image = core.layers[0].image();
        core.zoom.centerOn({image.width() / 2.0, image.height() / 2.0});
    }
}

void applyOptions(Box *box, const ImageOptions &options)
{
    lmb::LoupeMediaBox &core = box->box();
    switch (options.smoothing) {
    case ImageOptions::Smoothing::Auto:
        core.zoom.interpolation = lmb::Interpolation::Auto;
        break;
    case ImageOptions::Smoothing::Smooth:
        core.zoom.interpolation = lmb::Interpolation::Bilinear;
        break;
    case ImageOptions::Smoothing::Pixels:
        core.zoom.interpolation = lmb::Interpolation::Nearest;
        break;
    }
    core.zoom.enhancedUpscaling = options.enhancedUpscaling;
    core.zoom.downscaleFilter = options.reduction == ImageOptions::Reduction::Sharp ? lmb::DownscaleFilter::Lanczos
        : options.reduction == ImageOptions::Reduction::Blended                     ? lmb::DownscaleFilter::Trilinear
                                                                                    : lmb::DownscaleFilter::Mipmap;
    core.minimap.visible = options.minimap != ImageOptions::Minimap::Off;
    core.minimap.autoHide = options.minimap == ImageOptions::Minimap::WhenZoomed;
    core.minimap.corner = lmb::MinimapCorner(int(options.minimapCorner)); // same order
    core.minimap.size = double(std::clamp(options.minimapSize, 60, 600));
    core.transparencyBackground = options.checkerboard ? lmb::TransparencyBackground::Checkerboard
                                                       : lmb::TransparencyBackground::SolidColor;
    core.markers.style = lmb::MarkerStyle(int(options.markerStyle)); // same order
    core.markers.numbered = options.numberedMarkers;
    core.markers.colorMode = options.markerColorSequence ? lmb::MarkerColorMode::Sequence : lmb::MarkerColorMode::Single;
    core.doubleClickAction = options.doubleClickFits ? lmb::DoubleClickAction::Fit : lmb::DoubleClickAction::None;
    core.hardwareDecoding = options.hardwareDecoding ? lmb::HardwareDecoding::Auto : lmb::HardwareDecoding::Off;
}

Pixels pixelsOf(const lmb::Image &image)
{
    Pixels pixels;
    pixels.width = image.width();
    pixels.height = image.height();
    if (pixels.isNull())
        return pixels;
    pixels.data = QByteArray(reinterpret_cast<const char *>(image.data()), qsizetype(image.stride()) * image.height());
    return pixels;
}

lmb::Image imageOf(const Pixels &pixels)
{
    lmb::Image image(pixels.width, pixels.height);
    if (!pixels.isNull())
        std::memcpy(image.data(), pixels.data.constData(), size_t(pixels.data.size()));
    return image;
}

// Loads `bytes` into layer `index` of `box` (made when missing); the layer keeps its place, so
// zoom, position and markers stay.
bool loadInto(Box *box, std::size_t index, const QByteArray &bytes, const QString &fileName, QString *error)
{
    lmb::LoupeMediaBox &core = box->box();
    while (core.layers.count() <= index)
        core.layers.add();
    lmb::Layer &layer = core.layers[index];
    if (!layer.loadFromMemory(bytes.constData(), size_t(bytes.size()))) {
        if (error)
            error->clear(); // the host words it (translated)
        return false;
    }
    layer.name = QFileInfo(fileName).fileName().toStdString();
    return true;
}

class LmbImageView : public ImageView
{
public:
    explicit LmbImageView(QWidget *parent)
        : ImageView(parent)
        , m_box(new Box(this))
    {
        auto *layout = new QHBoxLayout(this);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->addWidget(m_box);
        setFocusProxy(m_box);
        prepareBox(m_box);
        connect(m_box, &Box::onMouseMove, this, [this](QPointF, QPointF image, bool) {
            if (!pointerMoved)
                return;
            // The file's pixel, also when the picture is turned or mirrored.
            const QPoint pixel = toPicturePixel(image);
            const QColor color = pixelAt(pixel);
            pointerMoved(pixel, color, color.isValid());
        });
        m_connections.emplace_back(m_box->box().onMarkerAdd.connect([this](lmb::Marker &) { notifyMarkers(); }));
        m_connections.emplace_back(m_box->box().onMarkerRemove.connect([this](lmb::Marker &) { notifyMarkers(); }));
    }

    bool showBytes(const QByteArray &bytes, const QString &fileName, QString *error) override
    {
        const bool loaded = loadInto(m_box, 0, bytes, fileName, error);
        applyAdjustments();
        return loaded;
    }

    bool showFile(const QString &path, QString *error) override
    {
        lmb::LoupeMediaBox &core = m_box->box();
        if (core.layers.count() == 0)
            core.layers.add();
        if (!core.layers[0].load(path.toStdString())) {
            if (error)
                error->clear(); // the host words it (translated)
            return false;
        }
        applyAdjustments();
        return true;
    }

    QSize contentSize() const override
    {
        const lmb::LoupeMediaBox &core = m_box->box();
        if (core.layers.count() == 0)
            return {};
        const lmb::Image &image = core.layers[0].image();
        return {image.width(), image.height()};
    }

    QColor pixelAt(QPoint pixel) const override
    {
        const QSize size = contentSize();
        if (pixel.x() < 0 || pixel.y() < 0 || pixel.x() >= size.width() || pixel.y() >= size.height())
            return {};
        const lmb::Color c = m_box->box().layers[0].image().pixelColor(pixel.x(), pixel.y());
        return QColor(c.r, c.g, c.b, c.a);
    }

    void zoomFit() override { m_box->box().zoom.zoomFit(); }
    void zoomOriginal() override { m_box->box().zoom.zoomOriginal(); }
    void zoomIn() override { m_box->box().zoom.zoomIn(); }
    void zoomOut() override { m_box->box().zoom.zoomOut(); }
    void setMarkerMode(bool on) override
    {
        if (on)
            m_box->box().markers.enterMarkerMode();
        else
            m_box->box().markers.exitMarkerMode();
    }
    bool markerMode() const override { return m_box->box().markers.markerModeActive(); }
    void clearMarkers() override { m_box->box().markers.removeAll(); }
    int markerCount() const override { return int(m_box->box().markers.count()); }
    void setOptions(const ImageOptions &options) override { applyOptions(m_box, options); }
    void zoomFill() override { m_box->box().zoom.zoomFill(); }
    void zoomTo(double factor) override { zoomCentered(m_box, factor); }
    double zoomFactor() const override { return m_box->box().zoom.factor; }
    void setAdjustments(const ImageAdjustments &adjustments) override
    {
        m_adjustments = adjustments;
        applyAdjustments();
    }
    ImageAdjustments adjustments() const override { return m_adjustments; }
    QPoint toPicturePixel(QPointF shown) const override
    {
        const lmb::LoupeMediaBox &core = m_box->box();
        if (core.layers.count() == 0)
            return {int(std::floor(shown.x())), int(std::floor(shown.y()))};
        const lmb::Layer &layer = core.layers[0];
        const lmb::PointF p = layer.transform.mapFromDocument({shown.x(), shown.y()}); // the mirroring undone
        const double w = layer.image().width();
        const double h = layer.image().height();
        double x = p.x;
        double y = p.y;
        switch (lmb::Rotation(layer.rotation)) {
        case lmb::Rotation::None:
            break;
        case lmb::Rotation::Rotate90: // file (x, y) is shown at (h - y, x)
            x = p.y;
            y = h - p.x;
            break;
        case lmb::Rotation::Rotate180:
            x = w - p.x;
            y = h - p.y;
            break;
        case lmb::Rotation::Rotate270: // file (x, y) is shown at (y, w - x)
            x = w - p.y;
            y = p.x;
            break;
        }
        return {int(std::floor(x)), int(std::floor(y))};
    }
    QImage picture() const override
    {
        if (m_box->box().layers.count() == 0)
            return {};
        return Box::toQImage(m_box->box().layers[0].image()).convertToFormat(QImage::Format_ARGB32);
    }

private:
    // Into the picture's layer (kept across edits of the bytes: set again after each load).
    void applyAdjustments()
    {
        lmb::LoupeMediaBox &core = m_box->box();
        if (core.layers.count() == 0)
            return;
        const ImageAdjustments &a = m_adjustments;
        lmb::AdjustmentSettings s;
        s.brightness = a.brightness;
        s.contrast = a.contrast;
        s.gamma = a.gamma;
        s.saturation = a.saturation;
        s.hue = a.hue;
        s.shadows = a.shadows;
        s.highlights = a.highlights;
        s.sharpen = a.sharpen;
        s.sharpenRadius = a.sharpenRadius;
        s.denoiseLumaSpatial = a.denoise;
        s.denoiseChromaSpatial = a.denoise;
        s.deblock = a.deblock;
        s.dering = a.dering;
        s.deband = a.deband;
        s.threshold = a.threshold;
        s.thresholdLevel = a.thresholdLevel;
        lmb::Layer &layer = core.layers[0];
        layer.adjustments.setSettings(s);
        layer.adjustments.enabled = a.enabled;
        const int quarter = a.enabled ? ((a.rotation / 90) % 4 + 4) % 4 : 0;
        if (lmb::Rotation(layer.rotation) != lmb::Rotation(quarter))
            layer.rotation = lmb::Rotation(quarter);
        const bool flipH = a.enabled && a.flipHorizontal;
        const bool flipV = a.enabled && a.flipVertical;
        if (bool(layer.transform.flipHorizontal) != flipH)
            layer.transform.flipHorizontal = flipH;
        if (bool(layer.transform.flipVertical) != flipV)
            layer.transform.flipVertical = flipV;
    }

    void notifyMarkers()
    {
        if (markersChanged)
            markersChanged();
    }

    Box *m_box;
    ImageAdjustments m_adjustments;
    std::vector<lmb::ScopedConnection> m_connections;
};

// Layers of the layer mode, bottom to top.
enum Slot : std::size_t { LeftPicture, RightPicture, DifferenceLayer, PixelsLayer };

class LmbCompareView : public ImageCompareView
{
public:
    explicit LmbCompareView(QWidget *parent)
        : ImageCompareView(parent)
        , m_splitter(new QSplitter(this))
    {
        auto *layout = new QHBoxLayout(this);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->addWidget(m_splitter);
        for (Box *&box : m_boxes) {
            box = new Box(m_splitter);
            prepareBox(box);
            connect(box, &Box::onMouseMove, this, [this](QPointF, QPointF image, bool inside) {
                if (pointerMoved)
                    pointerMoved(QPoint(int(std::floor(image.x())), int(std::floor(image.y()))), inside);
            });
        }
        m_boxes[1]->hide();
        setFocusProxy(m_boxes[0]);
    }

    bool setPictures(const QByteArray &left, const QString &leftName, const QByteArray &right, const QString &rightName,
                     QString *error) override
    {
        m_left = left;
        m_right = right;
        m_leftName = leftName;
        m_rightName = rightName;
        return rebuild(error);
    }

    void setMode(Mode mode) override
    {
        if (mode == m_mode)
            return;
        m_mode = mode;
        // The other arrangement starts empty: the pictures go in again (view and markers of the
        // first box stay).
        m_boxes[1]->box().unsync();
        m_boxes[1]->box().layers.clear();
        m_boxes[1]->box().markers.removeAll();
        m_boxes[0]->box().layers.clear();
        rebuild(nullptr);
    }
    Mode mode() const override { return m_mode; }

    void setTopOpacity(double opacity) override
    {
        m_opacity = std::clamp(opacity, 0.0, 1.0);
        if (m_mode == Mode::Layers && m_boxes[0]->box().layers.count() > RightPicture)
            m_boxes[0]->box().layers[RightPicture].opacity = m_opacity;
    }
    double topOpacity() const override { return m_opacity; }

    void setOverlayVisible(Overlay overlay, bool visible) override
    {
        m_overlays[size_t(overlay)] = visible;
        applyOverlays();
    }
    bool overlayVisible(Overlay overlay) const override { return m_overlays[size_t(overlay)]; }
    Stats stats() const override { return m_stats; }

    void zoomFit() override { m_boxes[0]->box().zoom.zoomFit(); }
    void zoomOriginal() override { m_boxes[0]->box().zoom.zoomOriginal(); }
    void setMarkerMode(bool on) override
    {
        for (Box *box : m_boxes) {
            if (on)
                box->box().markers.enterMarkerMode();
            else
                box->box().markers.exitMarkerMode();
        }
    }
    bool markerMode() const override { return m_boxes[0]->box().markers.markerModeActive(); }
    void clearMarkers() override
    {
        m_boxes[0]->box().markers.removeAll(); // the linked box follows
    }
    void setOptions(const ImageOptions &options) override
    {
        for (Box *box : m_boxes)
            applyOptions(box, options);
    }
    void zoomFill() override { m_boxes[0]->box().zoom.zoomFill(); } // the linked box follows
    void zoomTo(double factor) override { zoomCentered(m_boxes[0], factor); }

private:
    // The pictures into the boxes of the current mode, the difference computed again.
    bool rebuild(QString *error)
    {
        const bool parallel = m_mode == Mode::Parallel;
        Box *first = m_boxes[0];
        Box *second = parallel ? m_boxes[1] : m_boxes[0];
        m_boxes[1]->setVisible(parallel);
        if (!loadInto(first, LeftPicture, m_left, m_leftName, error))
            return false;
        const std::size_t rightSlot = parallel ? std::size_t(0) : std::size_t(RightPicture);
        if (!loadInto(second, rightSlot, m_right, m_rightName, error))
            return false;
        if (parallel) {
            second->box().layers[0].opacity = 1.0;
            first->syncWith(*second);
        } else {
            second->box().layers[RightPicture].opacity = m_opacity;
        }
        const Pixels a = pixelsOf(first->box().layers[LeftPicture].image());
        const Pixels b = pixelsOf(second->box().layers[rightSlot].image());
        const PixelDifference difference = comparePixels(a, b);
        m_stats = {difference.different, difference.total, difference.largest, QSize(a.width, a.height), QSize(b.width, b.height)};
        // The difference layers sit on top of the box with the second picture.
        lmb::LoupeMediaBox &target = second->box();
        const std::size_t base = rightSlot + 1;
        while (target.layers.count() < base + 2)
            target.layers.add();
        target.layers[base].setImage(imageOf(difference.gray));
        target.layers[base].name = "difference";
        target.layers[base + 1].setImage(imageOf(difference.marks));
        target.layers[base + 1].name = "pixels";
        m_overlayBase = base;
        applyOverlays();
        if (error)
            error->clear();
        return true;
    }

    void applyOverlays()
    {
        lmb::LoupeMediaBox &target = (m_mode == Mode::Parallel ? m_boxes[1] : m_boxes[0])->box();
        for (std::size_t i = 0; i < 2; ++i) {
            if (target.layers.count() > m_overlayBase + i)
                target.layers[m_overlayBase + i].visible = m_overlays[i];
        }
    }

    QSplitter *m_splitter;
    std::array<Box *, 2> m_boxes{};
    Mode m_mode = Mode::Layers;
    double m_opacity = 0.5;
    std::array<bool, 2> m_overlays{false, false};
    std::size_t m_overlayBase = DifferenceLayer;
    QByteArray m_left, m_right;
    QString m_leftName, m_rightName;
    Stats m_stats;
};

class LmbImageService : public ImageService
{
public:
    ImageView *createView(QWidget *parent) override { return new LmbImageView(parent); }
    ImageCompareView *createCompare(QWidget *parent) override { return new LmbCompareView(parent); }
};

} // namespace

} // namespace wplus

extern "C" WPLUS_IMAGEVIEW_EXPORT wplus::ImageService *wplus_image_service()
{
    static wplus::LmbImageService service;
    return &service;
}

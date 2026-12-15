#include "GraphicActions.h"

#include "AppSettings.h"
#include "BundledLibrary.h"
#include "ComparePage.h"
#include "DocumentPage.h"
#include "ImageAdjustDialog.h"
#include "ThemedIcons.h"

#include "core/Document.h"
#include "core/ImageTools.h"
#include "editor/EditorView.h"
#include "imageview/ImageService.h"

#include <QAction>
#include <QActionGroup>
#include <QApplication>
#include <QClipboard>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QLabel>
#include <QLibrary>
#include <QMenu>
#include <QSlider>
#include <QToolBar>
#include <QToolButton>

#include <type_traits>


namespace wplus {

QString GraphicActions::s_loadError;

ImageService *GraphicActions::service()
{
    static ImageService *loaded = [] () -> ImageService * {
        if (qEnvironmentVariable("WPLUS_IMAGEVIEW") == QLatin1String("none")) {
            s_loadError = QStringLiteral("WPLUS_IMAGEVIEW=none");
            return nullptr;
        }
        QLibrary *library = loadBundledLibrary(QStringLiteral("wplus_imageview"), &s_loadError); // never unloaded
        const auto factory = library ? reinterpret_cast<WplusImageServiceFactory>(library->resolve("wplus_image_service")) : nullptr;
        if (!factory) {
            if (library) {
                s_loadError = library->errorString();
                delete library;
            }
            return nullptr;
        }
        return factory();
    }();
    return loaded;
}

GraphicActions::GraphicActions(AppSettings *settings, Host host, QObject *parent)
    : QObject(parent)
    , m_settings(settings)
    , m_host(std::move(host))
    , m_menu(new QMenu(tr("&Image")))
    , m_bar(new QToolBar(tr("Image")))
{
    m_menu->setObjectName(QStringLiteral("imageMenu"));
    m_bar->setObjectName(QStringLiteral("imageToolBar"));
    m_bar->hide();
    m_bar->setToolButtonStyle(Qt::ToolButtonIconOnly); // actions without an icon show their short text
    connect(this, &QObject::destroyed, m_menu, &QObject::deleteLater);

    m_graphic = make("viewGraphic", tr("&Graphic View"), QStringLiteral("image-x-generic"));
    m_graphic->setCheckable(true);
    m_graphic->setShortcut(QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_G));
    m_graphic->setToolTip(tr("Shows the picture or video; the text and hex views stay available"));
    connect(m_graphic, &QAction::triggered, this, [this](bool on) { setGraphic(on ? int(DocumentPage::Graphic::Only) : 0); });
    m_graphic->setIconText(tr("Graphic"));
    m_beside = make("viewGraphicBeside", tr("Graphic and Text/Hex Side &by Side"));
    m_beside->setIconText(tr("Beside"));
    m_beside->setCheckable(true);
    m_beside->setToolTip(tr("The picture next to the text or hex view: edits of the bytes show at once"));
    // Both belong to the window's view modes (Text, Hex, side by side): checked, not switched off by a click.
    connect(m_beside, &QAction::triggered, this, [this](bool on) { setGraphic(on ? int(DocumentPage::Graphic::Beside) : 0); });
    // On the toolbar the view modes are one group in front: text, hex and graphic with one click
    // (hidden in compare tabs, where they do nothing).
    for (QAction *action : {m_graphic, m_beside})
        m_bar->removeAction(action);
    auto *modes = new QWidget(m_bar);
    modes->setObjectName(QStringLiteral("imageViewModes"));
    auto *modesLayout = new QHBoxLayout(modes);
    modesLayout->setContentsMargins(0, 0, 0, 0);
    modesLayout->setSpacing(0);
    QList<QAction *> modeActions = m_host.viewModes ? m_host.viewModes() : QList<QAction *>();
    modeActions.removeIf([](const QAction *action) { return action->objectName() == QLatin1String("viewMode:reading"); }); // not for pictures
    static const char *const shortTexts[] = {QT_TR_NOOP("Text"), QT_TR_NOOP("Hex"), QT_TR_NOOP("Text+Hex")};
    for (int i = 0; i < modeActions.size() && i < 3; ++i)
        modeActions[i]->setIconText(tr(shortTexts[i])); // the menus show text(), the buttons this
    modeActions << m_graphic << m_beside;
    for (QAction *action : modeActions) {
        auto *button = new QToolButton(modes);
        button->setDefaultAction(action);
        button->setAutoRaise(true);
        button->setToolButtonStyle(Qt::ToolButtonTextOnly);
        modesLayout->addWidget(button);
    }
    m_modesAction = m_bar->insertWidget(m_bar->actions().value(0), modes);

    m_fit = make("imageFit", tr("&Fit to Window"), QStringLiteral("zoom-fit-best"));
    connect(m_fit, &QAction::triggered, this, [this] {
        if (ImageView *view = currentImage())
            view->zoomFit();
        else if (ImageCompareView *compare = currentCompareView())
            compare->zoomFit();
    });
    m_actualSize = make("imageActualSize", tr("&Actual Size, Centered (100 %)"), QStringLiteral("zoom-original"));
    m_actualSize->setIconText(tr("100 %"));
    connect(m_actualSize, &QAction::triggered, this, [this] {
        if (ImageView *view = currentImage())
            view->zoomOriginal();
        else if (ImageCompareView *compare = currentCompareView())
            compare->zoomOriginal();
    });
    m_zoomIn = make("imageZoomIn", tr("Zoom &In"), QStringLiteral("zoom-in"));
    connect(m_zoomIn, &QAction::triggered, this, [this] {
        if (ImageView *view = currentImage())
            view->zoomIn();
    });
    m_zoomOut = make("imageZoomOut", tr("Zoom &Out"), QStringLiteral("zoom-out"));
    connect(m_zoomOut, &QAction::triggered, this, [this] {
        if (ImageView *view = currentImage())
            view->zoomOut();
    });
    m_fill = make("imageFill", tr("Fi&ll the Window"));
    m_fill->setToolTip(tr("The picture covers the whole view (centered; parts may be cut off)"));
    connect(m_fill, &QAction::triggered, this, [this] {
        if (ImageView *view = currentImage())
            view->zoomFill();
        else if (ImageCompareView *compare = currentCompareView())
            compare->zoomFill();
    });
    m_zoomLevels = m_menu->addMenu(tr("Zoom &Level"));
    m_zoomLevels->setObjectName(QStringLiteral("imageZoomLevels"));
    for (const int percent : {25, 50, 200, 400, 800}) {
        auto *level = new QAction(tr("%1 %, Centered").arg(percent), this); // found by id (shortcuts, palette)
        m_zoomLevels->addAction(level);
        level->setObjectName(QStringLiteral("imageZoom%1").arg(percent));
        connect(level, &QAction::triggered, this, [this, percent] {
            if (ImageView *view = currentImage())
                view->zoomTo(percent / 100.0);
            else if (ImageCompareView *compare = currentCompareView())
                compare->zoomTo(percent / 100.0);
        });
    }
    // On the toolbar one button: 100 % centered, the others in its drop-down.
    for (QAction *action : {m_fit, m_actualSize, m_fill})
        m_bar->removeAction(action);
    auto *zoomMenu = new QMenu(m_bar);
    zoomMenu->addActions({m_actualSize, m_fit, m_fill});
    zoomMenu->addSeparator();
    zoomMenu->addActions(m_zoomLevels->actions());
    m_zoomButton = new QToolButton(m_bar);
    m_zoomButton->setObjectName(QStringLiteral("imageZoomButton"));
    m_zoomButton->setDefaultAction(m_actualSize);
    m_zoomButton->setMenu(zoomMenu);
    m_zoomButton->setPopupMode(QToolButton::MenuButtonPopup);
    m_zoomButton->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    m_bar->insertWidget(m_zoomIn, m_zoomButton);
    m_menu->addSeparator();
    m_bar->addSeparator();
    m_markers = make("imageMarkers", tr("Set &Markers"), QStringLiteral("bookmark-new"));
    m_markers->setCheckable(true);
    m_markers->setToolTip(tr("A click places a marker, a right click removes the nearest one (otherwise Ctrl+click and "
                             "Ctrl+right click); compared pictures share them"));
    connect(m_markers, &QAction::triggered, this, [this](bool on) {
        if (ImageView *view = currentImage())
            view->setMarkerMode(on);
        else if (ImageCompareView *compare = currentCompareView())
            compare->setMarkerMode(on);
    });
    m_clearMarkers = make("imageClearMarkers", tr("&Remove All Markers"), QStringLiteral("edit-clear"));
    connect(m_clearMarkers, &QAction::triggered, this, [this] {
        if (ImageView *view = currentImage())
            view->clearMarkers();
        else if (ImageCompareView *compare = currentCompareView())
            compare->clearMarkers();
    });

    m_menu->addSeparator();
    m_bar->addSeparator();
    // Display switches, kept in the settings (Preferences > View > Graphic View has the rest).
    m_pixelExact = make("imagePixelExact", tr("Pi&xel-Exact (No Smoothing)"));
    m_pixelExact->setCheckable(true);
    m_pixelExact->setIconText(tr("1:1 Pixels"));
    m_pixelExact->setToolTip(tr("Hard pixels at every zoom instead of the smoothed picture: for pixel-exact work"));
    connect(m_pixelExact, &QAction::triggered, this, [this](bool on) {
        changeSetting([on](AppSettingsValues &values) { values.imagePixelExact = on; });
    });
    m_minimap = make("imageMinimap", tr("Show the Mini&map"));
    m_minimap->setCheckable(true);
    m_minimap->setIconText(tr("Minimap"));
    m_minimap->setToolTip(tr("A small overview of the picture in a corner while it is larger than the view"));
    connect(m_minimap, &QAction::triggered, this, [this](bool on) {
        changeSetting([on](AppSettingsValues &values) {
            values.imageMinimap = on ? (values.imageMinimap == QLatin1String("always") ? values.imageMinimap : QStringLiteral("zoomed"))
                                     : QStringLiteral("off");
        });
    });
    m_adjust = make("imageAdjust", tr("Ad&just Picture..."));
    m_adjust->setIconText(tr("Adjust"));
    m_adjust->setToolTip(tr("Brightness, contrast, colors, sharpness and more: only the view changes, not the file"));
    connect(m_adjust, &QAction::triggered, this, [this] {
        if (!m_adjustDialog) {
            m_adjustDialog = new ImageAdjustDialog(m_bar->window());
            m_adjustDialog->setAttribute(Qt::WA_DeleteOnClose);
        }
        m_adjustDialog->setView(currentImage());
        m_adjustDialog->show();
        m_adjustDialog->raise();
        m_adjustDialog->activateWindow();
    });
    // Turning and mirroring (the view only, like Adjust Picture).
    const auto orient = [this](const char *id, const QString &text, std::function<void(ImageAdjustments &)> change) {
        QAction *action = make(id, text);
        m_bar->removeAction(action); // menus only: the toolbar is full
        connect(action, &QAction::triggered, this, [this, change] {
            ImageView *view = currentImage();
            if (!view)
                return;
            ImageAdjustments values = view->adjustments();
            change(values);
            view->setAdjustments(values);
            if (m_adjustDialog && m_adjustDialog->view() == view)
                m_adjustDialog->reload();
        });
        return action;
    };
    m_rotateLeft = orient("imageRotateLeft", tr("Rotate &Left"), [](ImageAdjustments &a) { a.rotation = (a.rotation + 270) % 360; });
    m_rotateRight = orient("imageRotateRight", tr("&Rotate Right"), [](ImageAdjustments &a) { a.rotation = (a.rotation + 90) % 360; });
    m_flipHorizontal = orient("imageFlipHorizontal", tr("Mirror &Horizontally"), [](ImageAdjustments &a) { a.flipHorizontal = !a.flipHorizontal; });
    m_flipVertical = orient("imageFlipVertical", tr("Mirror &Vertically"), [](ImageAdjustments &a) { a.flipVertical = !a.flipVertical; });
    m_copyPicture = new QAction(tr("&Copy Picture"), this);
    m_copyPicture->setObjectName(QStringLiteral("imageCopyPicture"));
    m_copyPicture->setIcon(themedIcon(QStringLiteral("edit-copy"), QApplication::palette()));
    m_menu->addAction(m_copyPicture);
    connect(m_copyPicture, &QAction::triggered, this, [this] {
        if (ImageView *view = currentImage(); view && !view->picture().isNull())
            QGuiApplication::clipboard()->setImage(view->picture());
    });
    m_settingsAction = new QAction(tr("Graphic View &Settings..."), this);
    m_settingsAction->setObjectName(QStringLiteral("imageSettings"));
    m_menu->addAction(m_settingsAction);
    connect(m_settingsAction, &QAction::triggered, this, [this] {
        if (m_host.showSettings)
            m_host.showSettings();
    });
    connect(m_settings, &AppSettings::changed, this, [this] {
        applyOptions();
        update();
    });

    m_menu->addSeparator();
    m_bar->addSeparator();
    m_comparePictures = make("compareImages", tr("Compare as &Pictures"));
    m_comparePictures->setCheckable(true);
    m_comparePictures->setIconText(tr("Pictures"));
    m_comparePictures->setToolTip(tr("Compares two pictures pixel by pixel instead of their bytes"));
    connect(m_comparePictures, &QAction::triggered, this, [this](bool on) {
        if (ComparePage *page = m_host.currentCompare())
            setPictureCompare(page, on);
        update();
    });
    m_modes = new QActionGroup(this);
    m_layers = make("imageCompareLayers", tr("Compare on &Layers"));
    m_layers->setIconText(tr("Layers"));
    m_layers->setToolTip(tr("The second picture above the first; the slider sets its opacity"));
    m_parallel = make("imageCompareParallel", tr("Compare &Side by Side"));
    m_parallel->setIconText(tr("Side by Side"));
    m_parallel->setToolTip(tr("Both pictures next to each other; zoom, position and markers follow each other"));
    for (QAction *action : {m_layers, m_parallel}) {
        action->setCheckable(true);
        m_modes->addAction(action);
        connect(action, &QAction::triggered, this, [this, action] {
            if (ImageCompareView *compare = currentCompareView())
                compare->setMode(action == m_parallel ? ImageCompareView::Mode::Parallel : ImageCompareView::Mode::Layers);
            update();
        });
    }
    m_opacityLabel = new QLabel(tr("Opacity:"));
    m_opacityLabelAction = m_bar->addWidget(m_opacityLabel);
    m_opacity = new QSlider(Qt::Horizontal);
    m_opacity->setObjectName(QStringLiteral("imageOpacity"));
    m_opacity->setRange(0, 100);
    m_opacity->setValue(50);
    m_opacity->setFixedWidth(120);
    m_opacity->setToolTip(tr("The opacity of the second picture"));
    m_opacityAction = m_bar->addWidget(m_opacity);
    connect(m_opacity, &QSlider::valueChanged, this, [this](int value) {
        if (ImageCompareView *compare = currentCompareView())
            compare->setTopOpacity(value / 100.0);
    });
    m_difference = make("imageShowDifference", tr("Show the &Difference (Gray)"));
    m_difference->setIconText(tr("Difference"));
    m_difference->setToolTip(tr("A layer with how much each pixel differs: black equal, white 255"));
    m_pixels = make("imageShowPixels", tr("Show Differing &Pixels (Red)"));
    m_pixels->setIconText(tr("Red Pixels"));
    m_pixels->setToolTip(tr("A layer with every differing pixel in red; equal pixels stay transparent"));
    for (QAction *action : {m_difference, m_pixels}) {
        action->setCheckable(true);
        connect(action, &QAction::triggered, this, [this, action](bool on) {
            if (ImageCompareView *compare = currentCompareView())
                compare->setOverlayVisible(action == m_pixels ? ImageCompareView::Overlay::Pixels : ImageCompareView::Overlay::Difference, on);
        });
    }
}

QAction *GraphicActions::make(const char *id, const QString &text, const QString &icon)
{
    auto *action = new QAction(text, this);
    action->setObjectName(QLatin1String(id));
    if (!icon.isEmpty())
        action->setIcon(themedIcon(icon, QApplication::palette()));
    // The view actions go into the View menu itself (viewActions()), the rest into View > Image.
    if (qstrcmp(id, "viewGraphic") != 0 && qstrcmp(id, "viewGraphicBeside") != 0)
        m_menu->addAction(action);
    m_bar->addAction(action);
    return action;
}

QList<QAction *> GraphicActions::viewActions() const
{
    return {m_graphic, m_beside};
}

bool GraphicActions::looksLikeMedia(const DocumentPage *page)
{
    if (!page)
        return false;
    const Document *document = page->editor()->document();
    return detectMedia(document->read(0, 8192), document->filePath()) != MediaKind::None;
}

bool GraphicActions::ensureView(DocumentPage *page)
{
    if (page->graphicView())
        return true;
    ImageService *images = service();
    if (!images)
        return false;
    ImageView *view = images->createView(page);
    watch(view);
    view->pointerMoved = [this](QPoint pixel, QColor color, bool inside) {
        m_lastPixel = pixel;
        m_lastInside = inside;
        if (!inside || !m_host.showMessage)
            return;
        m_host.showMessage(tr("Pixel %1, %2: %3, alpha %4")
                               .arg(pixel.x())
                               .arg(pixel.y())
                               .arg(color.name(QColor::HexRgb).toUpper())
                               .arg(color.alpha()),
                           4000);
    };
    view->markersChanged = [this] { update(); };
    page->setGraphicView(view);
    connect(page, &DocumentPage::graphicChanged, this, [this, page] {
        if (page == m_host.currentPage())
            update();
        if (!page->graphicError().isEmpty() && page->graphicShown() && m_host.showMessage)
            m_host.showMessage(page->graphicError(), 8000);
    });
    return true;
}

void GraphicActions::openAsPicture(DocumentPage *page)
{
    if (!m_settings->values().openPicturesInGraphic || !looksLikeMedia(page) || !ensureView(page))
        return;
    page->setGraphicMode(DocumentPage::Graphic::Only);
}

bool GraphicActions::setPictureCompare(ComparePage *page, bool on)
{
    if (!on) {
        page->setImageView(nullptr);
        page->setByteMode(true); // pictures are binary files
        return true;
    }
    ImageService *images = service();
    if (!images)
        return false;
    ImageCompareView *view = images->createCompare(page);
    watch(view);
    view->setMode(m_settings->values().imageCompareMode == QLatin1String("parallel") ? ImageCompareView::Mode::Parallel
                                                                                      : ImageCompareView::Mode::Layers);
    view->setTopOpacity(m_opacity->value() / 100.0);
    view->pointerMoved = [this](QPoint pixel, bool inside) {
        m_lastPixel = pixel;
        m_lastInside = inside;
        if (inside && m_host.showMessage)
            m_host.showMessage(tr("Pixel %1, %2").arg(pixel.x()).arg(pixel.y()), 4000);
    };
    page->setImageView(view);
    return true;
}

void GraphicActions::prepareCompare(ComparePage *page)
{
    const auto isPicture = [](const Document *document) {
        return detectMedia(document->read(0, 8192), document->filePath()) == MediaKind::Image;
    };
    if (isPicture(page->document(true)) && isPicture(page->document(false)))
        setPictureCompare(page, true);
}

void GraphicActions::setGraphic(int mode)
{
    DocumentPage *page = m_host.currentPage();
    if (!page)
        return;
    if (mode != 0 && !ensureView(page)) {
        if (m_host.showMessage)
            m_host.showMessage(tr("The graphic view is not available: %1").arg(s_loadError.isEmpty() ? tr("w+ was built without LoupeMediaBox.") : s_loadError), 15000);
        update();
        return;
    }
    page->setGraphicMode(DocumentPage::Graphic(mode));
    update();
}

ImageView *GraphicActions::currentImage() const
{
    DocumentPage *page = m_host.currentPage();
    return page && page->graphicShown() ? page->graphicView() : nullptr;
}

ImageCompareView *GraphicActions::currentCompareView() const
{
    ComparePage *page = m_host.currentCompare();
    return page ? page->imageView() : nullptr;
}

ImageOptions GraphicActions::optionsFrom(const AppSettingsValues &values)
{
    ImageOptions options;
    options.smoothing = values.imagePixelExact ? ImageOptions::Smoothing::Pixels
        : values.imageSmoothing == QLatin1String("smooth") ? ImageOptions::Smoothing::Smooth
                                                           : ImageOptions::Smoothing::Auto;
    options.enhancedUpscaling = values.imageEnhancedUpscaling;
    options.reduction = values.imageReduction == QLatin1String("sharp") ? ImageOptions::Reduction::Sharp
        : values.imageReduction == QLatin1String("blended")             ? ImageOptions::Reduction::Blended
                                                                        : ImageOptions::Reduction::Fast;
    options.minimap = values.imageMinimap == QLatin1String("off") ? ImageOptions::Minimap::Off
        : values.imageMinimap == QLatin1String("always")           ? ImageOptions::Minimap::Always
                                                                   : ImageOptions::Minimap::WhenZoomed;
    static const QStringList corners{QStringLiteral("topLeft"), QStringLiteral("topRight"), QStringLiteral("bottomLeft"),
                                     QStringLiteral("bottomRight")};
    options.minimapCorner = ImageOptions::Corner(std::max<qsizetype>(0, corners.indexOf(values.imageMinimapCorner)));
    options.minimapSize = values.imageMinimapSize;
    options.checkerboard = values.imageCheckerboard;
    static const QStringList styles{QStringLiteral("crosshair"), QStringLiteral("cross"), QStringLiteral("circle"), QStringLiteral("dot")};
    options.markerStyle = ImageOptions::MarkerStyle(std::max<qsizetype>(0, styles.indexOf(values.imageMarkerStyle)));
    options.numberedMarkers = values.imageNumberedMarkers;
    options.markerColorSequence = values.imageMarkerColors;
    options.doubleClickFits = values.imageDoubleClickFits;
    options.hardwareDecoding = values.imageHardwareDecoding;
    return options;
}

template <class View>
void GraphicActions::watch(View *view)
{
    view->setOptions(optionsFrom(m_settings->values()));
    m_views.emplace_back(view);
    // Right clicks the library did not use (removing a marker) open w+'s menu.
    view->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(view, &QWidget::customContextMenuRequested, this, [this, view](QPoint at) {
        QMenu menu;
        if constexpr (std::is_same_v<View, ImageView>)
            fillContextMenu(&menu, view, m_lastPixel, m_lastInside);
        else
            fillCompareMenu(&menu);
        menu.exec(view->mapToGlobal(at));
    });
}

void GraphicActions::applyOptions()
{
    const ImageOptions options = optionsFrom(m_settings->values());
    std::erase_if(m_views, [](const QPointer<QWidget> &view) { return view.isNull(); });
    for (const QPointer<QWidget> &widget : m_views) {
        if (auto *view = dynamic_cast<ImageView *>(widget.data()))
            view->setOptions(options);
        else if (auto *compare = dynamic_cast<ImageCompareView *>(widget.data()))
            compare->setOptions(options);
    }
}

void GraphicActions::changeSetting(const std::function<void(AppSettingsValues &)> &change)
{
    AppSettingsValues values = m_settings->values();
    change(values);
    m_settings->setValues(values); // changed(): applyOptions()
}

void GraphicActions::fillContextMenu(QMenu *menu, ImageView *view, QPoint pixel, bool inside)
{
    update();
    // What the picture is and the pixel under the mouse.
    const QSize size = view->contentSize();
    if (size.isValid() && !size.isEmpty()) {
        QAction *info = menu->addAction(tr("%1 × %2 pixels").arg(size.width()).arg(size.height()));
        info->setObjectName(QStringLiteral("imageInfoSize"));
        info->setEnabled(false);
    }
    const QColor color = inside ? view->pixelAt(pixel) : QColor();
    if (color.isValid()) {
        const QString name = color.alpha() == 255 ? color.name(QColor::HexRgb).toUpper() : color.name(QColor::HexArgb).toUpper();
        QAction *copyColor = menu->addAction(tr("Copy Color %1").arg(name));
        copyColor->setObjectName(QStringLiteral("imageCopyColor"));
        connect(copyColor, &QAction::triggered, this, [name] { QGuiApplication::clipboard()->setText(name); });
        const QString position = QStringLiteral("%1, %2").arg(pixel.x()).arg(pixel.y());
        QAction *copyPosition = menu->addAction(tr("Copy Position %1").arg(position));
        copyPosition->setObjectName(QStringLiteral("imageCopyPosition"));
        connect(copyPosition, &QAction::triggered, this, [position] { QGuiApplication::clipboard()->setText(position); });
    }
    menu->addAction(m_copyPicture);
    menu->addAction(m_adjust);
    QMenu *orientation = menu->addMenu(tr("&Turn and Mirror"));
    orientation->setObjectName(QStringLiteral("imageOrientation"));
    orientation->addActions({m_rotateLeft, m_rotateRight, m_flipHorizontal, m_flipVertical});
    menu->addSeparator();
    for (QAction *action : {m_actualSize, m_fit, m_fill, m_zoomIn, m_zoomOut})
        menu->addAction(action);
    menu->addMenu(m_zoomLevels);
    menu->addSeparator();
    menu->addAction(m_pixelExact);
    menu->addAction(m_minimap);
    menu->addSeparator();
    menu->addAction(m_markers);
    menu->addAction(m_clearMarkers);
    if (m_host.viewModes) {
        QMenu *modes = menu->addMenu(tr("&View As"));
        modes->setObjectName(QStringLiteral("imageViewAs"));
        modes->addActions(m_host.viewModes());
    }
    menu->addSeparator();
    menu->addAction(m_settingsAction);
}

void GraphicActions::fillCompareMenu(QMenu *menu)
{
    update();
    for (QAction *action : {m_actualSize, m_fit, m_fill})
        menu->addAction(action);
    menu->addMenu(m_zoomLevels);
    menu->addSeparator();
    menu->addAction(m_pixelExact);
    menu->addAction(m_minimap);
    menu->addSeparator();
    menu->addAction(m_markers);
    menu->addAction(m_clearMarkers);
    menu->addSeparator();
    for (QAction *action : {m_layers, m_parallel, m_difference, m_pixels, m_comparePictures})
        menu->addAction(action);
    menu->addSeparator();
    menu->addAction(m_settingsAction);
}

void GraphicActions::update()
{
    if (m_updating)
        return;
    m_updating = true;
    DocumentPage *page = m_host.currentPage();
    ComparePage *compare = m_host.currentCompare();
    ImageView *image = currentImage();
    ImageCompareView *pictures = currentCompareView();
    const bool canShow = page && (page->graphicView() || looksLikeMedia(page));
    m_graphic->setEnabled(canShow);
    m_beside->setEnabled(canShow);
    m_graphic->setChecked(page && page->graphicShown() && page->graphicMode() == DocumentPage::Graphic::Only);
    m_beside->setChecked(page && page->graphicShown() && page->graphicMode() == DocumentPage::Graphic::Beside);
    const bool any = image || pictures;
    for (QAction *action : {m_fit, m_actualSize, m_fill, m_markers, m_clearMarkers})
        action->setEnabled(any);
    m_zoomLevels->setEnabled(any);
    m_zoomButton->setEnabled(any);
    m_zoomIn->setEnabled(image != nullptr);
    m_zoomOut->setEnabled(image != nullptr);
    m_markers->setChecked(image ? image->markerMode() : pictures && pictures->markerMode());
    const AppSettingsValues &values = m_settings->values();
    m_pixelExact->setEnabled(any);
    m_pixelExact->setChecked(values.imagePixelExact);
    m_minimap->setEnabled(any);
    m_minimap->setChecked(values.imageMinimap != QLatin1String("off"));
    m_copyPicture->setEnabled(image && !image->contentSize().isEmpty()); // picture() copies: only when used
    m_adjust->setEnabled(image != nullptr);
    for (QAction *action : {m_rotateLeft, m_rotateRight, m_flipHorizontal, m_flipVertical})
        action->setEnabled(image != nullptr);
    if (m_adjustDialog && m_adjustDialog->view() != image)
        m_adjustDialog->setView(image); // follows the tab
    // The comparison's part: only in a compare tab of two pictures.
    const bool comparing = compare && (pictures || (compare->isByteMode() && service() != nullptr
                                                     && detectMedia(compare->document(true)->read(0, 8192), compare->document(true)->filePath())
                                                            == MediaKind::Image));
    m_comparePictures->setVisible(comparing);
    m_comparePictures->setChecked(pictures != nullptr);
    const bool layers = pictures && pictures->mode() == ImageCompareView::Mode::Layers;
    for (QAction *action : {m_layers, m_parallel, m_difference, m_pixels})
        action->setVisible(pictures != nullptr);
    m_layers->setChecked(layers);
    m_parallel->setChecked(pictures && !layers);
    m_difference->setChecked(pictures && pictures->overlayVisible(ImageCompareView::Overlay::Difference));
    m_pixels->setChecked(pictures && pictures->overlayVisible(ImageCompareView::Overlay::Pixels));
    m_opacityAction->setVisible(layers);
    m_opacityLabelAction->setVisible(layers);
    if (pictures) {
        const QSignalBlocker block(m_opacity);
        m_opacity->setValue(int(pictures->topOpacity() * 100 + 0.5));
    }
    // Only for pictures (also while their text or hex view is shown, to switch back), like the
    // format toolbar for Markdown.
    m_modesAction->setVisible(!compare);
    m_bar->setVisible(any || comparing || canShow);
    m_menu->menuAction()->setVisible(true);
    m_updating = false;
}

} // namespace wplus

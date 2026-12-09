#pragma once

#include <QObject>
#include <QPoint>
#include <QPointer>

#include <functional>
#include <vector>

class QAction;
class QActionGroup;
class QLabel;
class QMenu;
class QSlider;
class QToolBar;
class QToolButton;

namespace wplus {

class AppSettings;
struct AppSettingsValues;
struct ImageOptions;
class ImageView;
class ImageCompareView;
class ComparePage;
class DocumentPage;
class ImageService;

// The graphic view's commands: View > Graphic View / Beside, View > Image (zoom,
// markers, the picture comparison) and the image toolbar, which is only shown while a picture
// is (like the format toolbar for Markdown). Loads the library wplus_imageview (LoupeMediaBox)
// the first time a picture is shown.
class GraphicActions : public QObject
{
    Q_OBJECT

public:
    struct Host
    {
        std::function<DocumentPage *()> currentPage;
        std::function<ComparePage *()> currentCompare;
        std::function<void(const QString &text, int timeout)> showMessage;
        std::function<void()> showSettings;              // Preferences > View > Graphic View
        std::function<QList<QAction *>()> viewModes;     // the View menu's Text/Hex/... for the context menu
    };
    GraphicActions(AppSettings *settings, Host host, QObject *parent = nullptr);

    // The library, loaded on the first call; nullptr when it is missing (w+ built without
    // LoupeMediaBox) or WPLUS_IMAGEVIEW=none.
    static ImageService *service();
    // Why service() gave nullptr (the loader's message), empty if it loaded.
    static QString loadError() { return s_loadError; }

    // View > Graphic View and Graphic View Beside, for the view menu (after the text/hex modes).
    QList<QAction *> viewActions() const;
    QMenu *menu() const { return m_menu; }   // View > Image
    QToolBar *toolBar() const { return m_bar; }

    // A page that may show a picture gets the graphic view (made on first use); false without the library.
    bool ensureView(DocumentPage *page);
    // A document just opened: pictures and videos go to the graphic view (setting
    // "openPicturesInGraphic").
    void openAsPicture(DocumentPage *page);
    // A new comparison: two pictures are compared as pictures (on layers or side by side, by the setting).
    void prepareCompare(ComparePage *page);
    // Whether the page's document looks like a picture or a video (by its first bytes and name).
    static bool looksLikeMedia(const DocumentPage *page);

    // Enabled/checked states and the toolbar's visibility for the current tab.
    void update();

    // The settings as the library takes them.
    static ImageOptions optionsFrom(const AppSettingsValues &values);
    // The context menu of a picture (pixel under the mouse) or of a comparison; for tests.
    void fillContextMenu(QMenu *menu, ImageView *view, QPoint pixel, bool inside);
    void fillCompareMenu(QMenu *menu);

private:
    QAction *make(const char *id, const QString &text, const QString &icon = {});
    void setGraphic(int mode); // DocumentPage::Graphic
    bool setPictureCompare(ComparePage *page, bool on);
    class ImageView *currentImage() const;
    void applyOptions();                      // the settings into every view
    void changeSetting(const std::function<void(AppSettingsValues &)> &change);
    template <class View>
    void watch(View *view);
    class ImageCompareView *currentCompareView() const;

    AppSettings *m_settings;
    Host m_host;
    QMenu *m_menu;
    QToolBar *m_bar;
    QAction *m_graphic;
    QAction *m_beside;
    QAction *m_fit;
    QAction *m_actualSize;
    QAction *m_zoomIn;
    QAction *m_zoomOut;
    QAction *m_markers;
    QAction *m_clearMarkers;
    QAction *m_comparePictures;
    QActionGroup *m_modes;
    QAction *m_layers;
    QAction *m_parallel;
    QAction *m_difference;
    QAction *m_pixels;
    QSlider *m_opacity;
    QAction *m_opacityAction = nullptr;
    QLabel *m_opacityLabel;
    QAction *m_opacityLabelAction = nullptr;
    QAction *m_fill;
    QAction *m_modesAction = nullptr;
    QMenu *m_zoomLevels;
    QToolButton *m_zoomButton;
    QAction *m_pixelExact;
    QAction *m_minimap;
    QAction *m_copyPicture;
    QAction *m_adjust;
    QAction *m_rotateLeft;
    QAction *m_rotateRight;
    QAction *m_flipHorizontal;
    QAction *m_flipVertical;
    QPointer<class ImageAdjustDialog> m_adjustDialog;
    QAction *m_settingsAction;
    std::vector<QPointer<QWidget>> m_views; // every ImageView/ImageCompareView made, for setOptions
    QPoint m_lastPixel;
    bool m_lastInside = false;
    bool m_updating = false;
    static QString s_loadError;
};

} // namespace wplus

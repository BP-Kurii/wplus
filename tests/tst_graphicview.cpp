// The graphic view: pictures open in a LoupeMediaBox view, follow edits of their bytes,
// beside the text/hex views too, kept in the session; two pictures compared on layers or side by
// side; the image toolbar only while a picture is shown. Skipped when w+ was built without
// LoupeMediaBox.
#include "TestUtil.h"
#include "app/AppSettings.h"
#include "app/ComparePage.h"
#include "app/DocumentPage.h"
#include "app/GraphicActions.h"
#include "app/ImageAdjustDialog.h"
#include "app/MainWindow.h"
#include "app/RemoteControl.h"
#include "core/Document.h"
#include "editor/EditorView.h"
#include "imageview/ImageService.h"

#include <QAction>
#include <QBuffer>
#include <QImage>
#include <QCheckBox>
#include <QJsonObject>
#include <QLabel>
#include <QPushButton>
#include <QSettings>
#include <QSlider>
#include <QTest>
#include <QToolBar>
#include <QToolButton>
#include <QMenu>

using namespace wplus;

namespace {

// A 24-bit BMP, bottom-up rows padded to 4 bytes; `colors` row by row from the top, 0xRRGGBB.
QByteArray bmp(int width, int height, const std::vector<quint32> &colors)
{
    const int rowSize = (width * 3 + 3) / 4 * 4;
    QByteArray pixels;
    for (int y = height - 1; y >= 0; --y) {
        QByteArray row;
        for (int x = 0; x < width; ++x) {
            const quint32 c = colors[size_t(y * width + x)];
            row += char(c & 0xff);
            row += char(c >> 8 & 0xff);
            row += char(c >> 16 & 0xff);
        }
        row += QByteArray(rowSize - row.size(), '\0');
        pixels += row;
    }
    const auto le32 = [](quint32 v) {
        const char bytes[4] = {char(v & 0xff), char(v >> 8 & 0xff), char(v >> 16 & 0xff), char(v >> 24)};
        return QByteArray(bytes, 4);
    };
    QByteArray file("BM", 2);
    file += le32(quint32(54 + pixels.size()));
    file += le32(0);
    file += le32(54);
    file += le32(40);
    file += le32(quint32(width));
    file += le32(quint32(height));
    file += QByteArray("\x01\0\x18\0", 4);
    file += le32(0);
    file += le32(quint32(pixels.size()));
    file += le32(2835) + le32(2835) + le32(0) + le32(0);
    return file + pixels;
}

QByteArray png(int width, int height, QRgb color, QPoint spot = {-1, -1}, QRgb spotColor = 0)
{
    QImage image(width, height, QImage::Format_ARGB32);
    image.fill(color);
    if (spot.x() >= 0)
        image.setPixel(spot, spotColor);
    QBuffer buffer;
    buffer.open(QIODevice::WriteOnly);
    image.save(&buffer, "PNG");
    return buffer.data();
}

QAction *action(MainWindow &window, const char *id)
{
    return window.findChild<QAction *>(QLatin1String(id));
}

} // namespace

class GraphicViewTest : public QObject
{
    Q_OBJECT

private:
    std::unique_ptr<QTemporaryDir> m_dir;
    std::unique_ptr<AppSettings> m_settings;
    std::unique_ptr<MainWindow> m_window;

    void createWindow()
    {
        m_window.reset();
        m_settings = std::make_unique<AppSettings>(std::make_unique<QSettings>(m_dir->filePath("settings.ini"), QSettings::IniFormat));
        m_window = std::make_unique<MainWindow>(m_settings.get());
        m_window->resize(1200, 800);
        m_window->show();
    }
    QToolBar *imageBar() { return m_window->findChild<QToolBar *>(QStringLiteral("imageToolBar")); }
    // compareFiles makes a new compare tab: the one not there before.
    ComparePage *compare(const QString &left, const QString &right)
    {
        const QList<ComparePage *> before = m_window->findChildren<ComparePage *>();
        m_window->compareFiles(left, right);
        for (ComparePage *page : m_window->findChildren<ComparePage *>())
            if (!before.contains(page))
                return page;
        return nullptr;
    }

private slots:
    void initTestCase()
    {
        if (!GraphicActions::service())
            QSKIP("w+ was built without LoupeMediaBox (WPLUS_LOUPEMEDIABOX_DIR)");
    }
    void init()
    {
        m_dir = std::make_unique<QTemporaryDir>();
        createWindow();
    }
    void cleanup()
    {
        m_window.reset();
        m_settings.reset();
    }

    void picturesOpenInTheGraphicView()
    {
        const QString path = test::writeFile(*m_dir, "two.bmp", bmp(2, 2, {0xff0000, 0x00ff00, 0x0000ff, 0xffffff}));
        m_window->openFiles({path});
        DocumentPage *page = m_window->currentPage();
        QVERIFY(page->graphicShown());
        QCOMPARE(page->graphicMode(), DocumentPage::Graphic::Only);
        QVERIFY(page->graphicError().isEmpty());
        ImageView *view = page->graphicView();
        QCOMPARE(view->contentSize(), QSize(2, 2));
        QCOMPARE(view->pixelAt({0, 0}), QColor(255, 0, 0));
        QCOMPARE(view->pixelAt({1, 1}), QColor(255, 255, 255));
        QVERIFY(!view->pixelAt({2, 0}).isValid());
        QVERIFY(action(*m_window, "viewGraphic")->isChecked());
        QVERIFY(!action(*m_window, "viewMode:hex")->isChecked()); // one view mode at a time
        QVERIFY(imageBar()->isVisible());
        // The hex view stays behind it (a binary file).
        QCOMPARE(page->mode(), DocumentPage::Mode::Hex);

        // A text file: no graphic view, no image toolbar, the commands off.
        m_window->openFiles({test::writeFile(*m_dir, "a.txt", "text\n")});
        QVERIFY(!m_window->currentPage()->graphicShown());
        QVERIFY(!imageBar()->isVisible());
        QVERIFY(!action(*m_window, "viewGraphic")->isEnabled());
        // Back to the picture: the toolbar again.
        m_window->openFiles({path});
        QVERIFY(imageBar()->isVisible());

        // Switched off by the setting.
        AppSettingsValues values = m_settings->values();
        values.openPicturesInGraphic = false;
        m_settings->setValues(values);
        m_window->openFiles({test::writeFile(*m_dir, "other.png", png(3, 3, qRgb(1, 2, 3)))});
        QVERIFY(!m_window->currentPage()->graphicShown());
        QVERIFY(action(*m_window, "viewGraphic")->isEnabled()); // available on demand
        action(*m_window, "viewGraphic")->trigger();
        QVERIFY(m_window->currentPage()->graphicShown());
        QCOMPARE(m_window->currentPage()->graphicView()->contentSize(), QSize(3, 3));
    }

    void editedBytesShowAtOnce()
    {
        const QString path = test::writeFile(*m_dir, "edit.bmp", bmp(2, 2, {0xff0000, 0x00ff00, 0x0000ff, 0xffffff}));
        m_window->openFiles({path});
        DocumentPage *page = m_window->currentPage();
        // Beside the hex view: both visible.
        action(*m_window, "viewGraphicBeside")->trigger();
        QCOMPARE(page->graphicMode(), DocumentPage::Graphic::Beside);
        QVERIFY(page->hex()->isVisible());
        QVERIFY(page->graphicView()->isVisible());
        // The top left pixel is the last row in the file: 54 + one padded row (8 bytes). BGR.
        Document *document = page->editor()->document();
        document->replace(54 + 8, 3, QByteArray("\x10\x20\x30", 3));
        QTRY_COMPARE(page->graphicView()->pixelAt({0, 0}), QColor(0x30, 0x20, 0x10));
        // Not decodable (a PNG signature, nothing behind it): the reason is given; the bytes back, the picture back.
        const QByteArray original = document->read(0, document->size());
        document->replace(0, document->size(), QByteArray("\x89PNG\r\n\x1a\n\0\0\0\x0dIHDRbroken", 24));
        QTRY_VERIFY(!page->graphicError().isEmpty());
        document->replace(0, document->size(), original);
        QTRY_VERIFY(page->graphicError().isEmpty());
        QCOMPARE(page->graphicView()->pixelAt({0, 0}), QColor(0x30, 0x20, 0x10));
        // The command line's view modes are the same choice.
        QJsonObject answer = m_window->remoteControl()->call("view.mode", {{"mode", "beside"}});
        QCOMPARE(answer.value("result").toObject().value("graphic").toString(), QStringLiteral("beside"));
        answer = m_window->remoteControl()->call("view.mode", {{"mode", "hex"}});
        QCOMPARE(answer.value("result").toObject().value("graphic").toString(), QStringLiteral("off"));
        action(*m_window, "viewGraphicBeside")->trigger();
        // Off: the hex view alone (the view modes are one choice).
        action(*m_window, "viewMode:hex")->trigger();
        QVERIFY(!page->graphicShown());
        QCOMPARE(page->mode(), DocumentPage::Mode::Hex);
        QVERIFY(!page->graphicView()->isVisible());
    }

    // A picture changed by another program: the notice bar like for text, reload shows the new
    // picture, Compare opens a picture comparison with the file on disk.
    void changesByOtherProgramsAreNoticed()
    {
        const QString path = test::writeFile(*m_dir, "outside.png", png(4, 4, qRgb(10, 10, 10)));
        m_window->openFiles({path});
        DocumentPage *page = m_window->currentPage();
        QVERIFY(page->graphicShown());
        QTest::qWait(20); // a new modification time
        test::writeFile(*m_dir, "outside.png", png(4, 4, qRgb(10, 10, 10), {1, 1}, qRgb(200, 0, 0)));
        m_window->checkExternalChanges();
        QWidget *bar = m_window->findChild<QWidget *>(QStringLiteral("externalChangeBar"));
        QVERIFY(!bar->isHidden());
        // Compare: the two pictures pixel by pixel.
        const QList<ComparePage *> before = m_window->findChildren<ComparePage *>();
        m_window->findChild<QPushButton *>(QStringLiteral("compareButton"))->click();
        ComparePage *compared = nullptr;
        for (ComparePage *candidate : m_window->findChildren<ComparePage *>())
            if (!before.contains(candidate))
                compared = candidate;
        QVERIFY(compared);
        QVERIFY(compared->isImageMode());
        QCOMPARE(compared->imageView()->stats().different, 1);
        // Reload: the new picture in the graphic view.
        m_window->openFiles({path});
        m_window->checkExternalChanges();
        QVERIFY(!bar->isHidden());
        m_window->findChild<QPushButton *>(QStringLiteral("reloadButton"))->click();
        QTRY_COMPARE(page->graphicView()->pixelAt({1, 1}), QColor(200, 0, 0));
        QVERIFY(page->graphicShown());
    }

    // The image toolbar: view modes to switch back from text/hex, the zoom button with its
    // drop-down, pixel-exact and minimap kept in the settings, the context menu, adjustments.
    void toolbarMenusAndAdjustments()
    {
        const QString path = test::writeFile(*m_dir, "tools.png", png(40, 30, qRgb(100, 100, 100), {3, 4}, qRgb(255, 0, 0)));
        m_window->openFiles({path});
        DocumentPage *page = m_window->currentPage();
        ImageView *view = page->graphicView();
        auto *modes = imageBar()->findChild<QWidget *>(QStringLiteral("imageViewModes"));
        QVERIFY(modes && modes->isVisible());
        QCOMPARE(modes->findChildren<QToolButton *>().size(), 5);
        // Text view: the toolbar stays, the graphic comes back with one click.
        action(*m_window, "viewMode:text")->trigger();
        QVERIFY(!page->graphicShown());
        QVERIFY(imageBar()->isVisible());
        action(*m_window, "viewGraphic")->trigger();
        QVERIFY(page->graphicShown());

        // Zoom: the button is 100 % centered, the drop-down has the others.
        auto *zoom = imageBar()->findChild<QToolButton *>(QStringLiteral("imageZoomButton"));
        QVERIFY(zoom && zoom->menu());
        QCOMPARE(zoom->defaultAction(), action(*m_window, "imageActualSize"));
        QVERIFY(zoom->menu()->actions().contains(action(*m_window, "imageFill")));
        action(*m_window, "imageZoom400")->trigger();
        QCOMPARE(view->zoomFactor(), 4.0);
        zoom->defaultAction()->trigger();
        QCOMPARE(view->zoomFactor(), 1.0);

        // Pixel-exact and the minimap: switches kept in the settings.
        action(*m_window, "imagePixelExact")->trigger();
        QVERIFY(m_settings->values().imagePixelExact);
        QCOMPARE(GraphicActions::optionsFrom(m_settings->values()).smoothing, ImageOptions::Smoothing::Pixels);
        QVERIFY(action(*m_window, "imageMinimap")->isChecked());
        action(*m_window, "imageMinimap")->trigger();
        QCOMPARE(m_settings->values().imageMinimap, QStringLiteral("off"));
        {
            AppSettingsValues values = m_settings->values();
            values.imageReduction = QStringLiteral("sharp");
            values.imageMarkerStyle = QStringLiteral("dot");
            values.imageMinimapSize = 300;
            m_settings->setValues(values);
            AppSettings reread(std::make_unique<QSettings>(m_dir->filePath("settings.ini"), QSettings::IniFormat));
            QCOMPARE(reread.values().imageReduction, QStringLiteral("sharp"));
            QCOMPARE(reread.values().imageMarkerStyle, QStringLiteral("dot"));
            QCOMPARE(reread.values().imageMinimapSize, 300);
            QCOMPARE(reread.values().imageMinimap, QStringLiteral("off"));
            QVERIFY(reread.values().imagePixelExact);
        }

        // The context menu: size, the pixel's color, the commands.
        QMenu menu;
        m_window->findChild<GraphicActions *>()->fillContextMenu(&menu, view, {3, 4}, true);
        QStringList texts;
        for (QAction *entry : menu.actions())
            texts << entry->text();
        QVERIFY2(texts.contains(QStringLiteral("40 × 30 pixels")), qPrintable(texts.join('|')));
        QVERIFY(texts.contains(QStringLiteral("Copy Color #FF0000")));
        QVERIFY(menu.actions().contains(action(*m_window, "imageAdjust")));
        QVERIFY(menu.findChild<QMenu *>(QStringLiteral("imageViewAs")));

        // Adjustments: the view changes, the bytes and pixelAt not.
        const QByteArray bytes = test::readFile(path);
        action(*m_window, "imageAdjust")->trigger();
        auto *dialog = m_window->findChild<ImageAdjustDialog *>();
        QVERIFY(dialog && dialog->isVisible());
        QCOMPARE(dialog->view(), view);
        dialog->setValue(QStringLiteral("brightness"), 0.5);
        QCOMPARE(view->adjustments().brightness, 0.5);
        QCOMPARE(page->editor()->document()->read(0, bytes.size()), bytes);
        QVERIFY(!page->editor()->document()->isModified());
        QCOMPARE(view->pixelAt({3, 4}), QColor(255, 0, 0));
        // Turned and mirrored: positions stay those of the file's picture (40 x 30, red at 3, 4).
        action(*m_window, "imageRotateRight")->trigger();
        QCOMPARE(view->adjustments().rotation, 90);
        QCOMPARE(dialog->findChild<QLabel *>(QStringLiteral("imageAdjustAngle"))->text(), QStringLiteral("90°"));
        // Shown 30 x 40: file (x, y) at (30 - y, x); the red pixel at (25.5, 3.5).
        QCOMPARE(view->toPicturePixel({25.5, 3.5}), QPoint(3, 4));
        QCOMPARE(view->pixelAt(view->toPicturePixel({25.5, 3.5})), QColor(255, 0, 0));
        dialog->findChild<QPushButton *>(QStringLiteral("imageAdjustRotateRight"))->click();
        QCOMPARE(view->adjustments().rotation, 180);
        QCOMPARE(view->toPicturePixel({36.5, 25.5}), QPoint(3, 4)); // (40 - x, 30 - y)
        action(*m_window, "imageRotateLeft")->trigger();
        action(*m_window, "imageRotateLeft")->trigger();
        QCOMPARE(view->adjustments().rotation, 0);
        action(*m_window, "imageRotateLeft")->trigger();
        QCOMPARE(view->adjustments().rotation, 270);
        QCOMPARE(view->toPicturePixel({4.5, 36.5}), QPoint(3, 4)); // file (x, y) at (y, 40 - x)
        action(*m_window, "imageRotateRight")->trigger();
        action(*m_window, "imageFlipHorizontal")->trigger();
        QVERIFY(view->adjustments().flipHorizontal);
        QVERIFY(dialog->findChild<QCheckBox *>(QStringLiteral("imageAdjustFlipHorizontal"))->isChecked());
        QCOMPARE(view->toPicturePixel({36.5, 4.5}), QPoint(3, 4));
        dialog->findChild<QCheckBox *>(QStringLiteral("imageAdjustFlipVertical"))->setChecked(true);
        QVERIFY(view->adjustments().flipVertical);
        QCOMPARE(view->toPicturePixel({36.5, 25.5}), QPoint(3, 4));
        QCOMPARE(page->editor()->document()->read(0, bytes.size()), bytes);
        dialog->findChild<QPushButton *>(QStringLiteral("imageAdjustReset"))->click();
        QCOMPARE(view->adjustments(), ImageAdjustments());
        // Another tab: the dialog follows.
        m_window->openFiles({test::writeFile(*m_dir, "t.txt", "x\n")});
        QCOMPARE(dialog->view(), nullptr);
        dialog->close();
    }

    void keptInTheSession()
    {
        const QString shown = test::writeFile(*m_dir, "shown.png", png(4, 4, qRgb(9, 9, 9)));
        const QString off = test::writeFile(*m_dir, "off.png", png(4, 4, qRgb(9, 9, 9)));
        m_window->openFiles({shown});
        action(*m_window, "viewGraphicBeside")->trigger();
        m_window->openFiles({off});
        action(*m_window, "viewMode:hex")->trigger(); // switched off for this picture
        QVERIFY(!m_window->currentPage()->graphicShown());
        m_window->saveSessionNow();
        QVERIFY(m_window->close());
        createWindow();
        m_window->restoreSession();
        for (const QString &name : {QStringLiteral("shown.png"), QStringLiteral("off.png")}) {
            m_window->openFiles({m_dir->filePath(name)});
            DocumentPage *page = m_window->currentPage();
            QTRY_VERIFY(page && page->editor()->document()->filePath().endsWith(name));
            if (name == QLatin1String("shown.png"))
                QCOMPARE(page->graphicMode(), DocumentPage::Graphic::Beside);
            else
                QVERIFY(!page->graphicShown());
        }
    }

    void picturesAreComparedPixelByPixel()
    {
        const QString a = test::writeFile(*m_dir, "a.png", png(5, 4, qRgb(100, 100, 100)));
        const QString b = test::writeFile(*m_dir, "b.png", png(5, 4, qRgb(100, 100, 100), {2, 1}, qRgb(100, 140, 100)));
        ComparePage *page = compare(a, b);
        QVERIFY(page);
        QVERIFY(page->isImageMode());
        ImageCompareView *view = page->imageView();
        QCOMPARE(view->stats().different, 1);
        QCOMPARE(view->stats().total, 20);
        QCOMPARE(view->stats().largest, 40);
        QCOMPARE(view->mode(), ImageCompareView::Mode::Layers); // the default setting
        QVERIFY(imageBar()->isVisible());
        QVERIFY(action(*m_window, "imageCompareLayers")->isChecked());
        auto *opacity = imageBar()->findChild<QSlider *>(QStringLiteral("imageOpacity"));
        QVERIFY(opacity && opacity->isVisible()); // not in the overflow: the bar has a row of its own
        opacity->setValue(80);
        QCOMPARE(view->topOpacity(), 0.8);
        action(*m_window, "imageShowPixels")->trigger();
        QVERIFY(view->overlayVisible(ImageCompareView::Overlay::Pixels));
        QVERIFY(!view->overlayVisible(ImageCompareView::Overlay::Difference));
        // Side by side: the slider goes, the difference stays.
        action(*m_window, "imageCompareParallel")->trigger();
        QCOMPARE(view->mode(), ImageCompareView::Mode::Parallel);
        QTRY_VERIFY(!opacity->isVisible()); // the toolbar lays out later
        QCOMPARE(view->stats().different, 1);
        QVERIFY(view->overlayVisible(ImageCompareView::Overlay::Pixels));
        // An edit of a side compares again.
        Document *left = page->document(true);
        const QByteArray same = test::readFile(b);
        left->replace(0, left->size(), same);
        QTRY_COMPARE(page->imageView()->stats().different, 0);
        // Bytes instead of pixels, and back.
        action(*m_window, "compareImages")->trigger();
        QVERIFY(!page->isImageMode());
        QVERIFY(page->isByteMode());
        action(*m_window, "compareImages")->trigger();
        QVERIFY(page->isImageMode());

        // The setting chooses the start: side by side.
        AppSettingsValues values = m_settings->values();
        values.imageCompareMode = QStringLiteral("parallel");
        m_settings->setValues(values);
        ComparePage *second = compare(b, a);
        QCOMPARE(second->imageView()->mode(), ImageCompareView::Mode::Parallel);
        // Text files are compared as text.
        ComparePage *texts = compare(test::writeFile(*m_dir, "x.txt", "a\n"), test::writeFile(*m_dir, "y.txt", "b\n"));
        QVERIFY(!texts->isImageMode());
        QVERIFY(!imageBar()->isVisible());
    }
};

QTEST_MAIN(GraphicViewTest)
#include "tst_graphicview.moc"

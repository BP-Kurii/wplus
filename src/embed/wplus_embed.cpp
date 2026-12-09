#include "wplus/wplus_embed.h"
#include "wplus_version.h"

#include "core/Document.h"
#include "core/LineDecoder.h"
#include "editor/EditorView.h"

#include <QApplication>
#include <QPointer>
#include <QScreen>
#include <QVBoxLayout>
#include <QWindow>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>

using wplus::Document;
using wplus::EditorSettings;
using wplus::EditorView;
using wplus::WrapMode;

struct WPlusEditor
{
    std::unique_ptr<QWidget> container; // native child of the host window
    std::unique_ptr<QWindow> foreignParent;
    Document *document = nullptr; // owned by the container
    EditorView *view = nullptr;   // owned by the container
    WPlusEditorCallback callback = nullptr;
    void *userData = nullptr;
    std::string encoding; // keeps wplus_editor_encoding()'s result alive
};

namespace {

thread_local std::string g_lastError;

int fail(const QString &message)
{
    g_lastError = message.toStdString();
    return -1;
}

int ok()
{
    g_lastError.clear();
    return 0;
}

// Qt needs argc/argv that outlive the application object.
int g_argc = 1;
char g_argument0[] = "wplus_embed";
char *g_argv[] = {g_argument0, nullptr};

// A fatal Qt error (e.g. no platform plugin) would call abort(), which shows a
// modal "Debug Error!" dialog in debug builds and blocks the host. Report it
// and end the process instead.
void fatalMessageHandler(QtMsgType type, const QMessageLogContext &, const QString &message)
{
    std::fprintf(stderr, "wplus_embed: %s\n", qPrintable(message));
    std::fflush(stderr);
    if (type == QtFatalMsg)
        std::_Exit(3);
}

template <typename Function>
int guarded(Function &&function)
{
    try {
        return function();
    } catch (const std::exception &error) {
        return fail(QString::fromLocal8Bit(error.what()));
    } catch (...) {
        return fail(QStringLiteral("unknown error"));
    }
}

void notify(WPlusEditor *editor, int event)
{
    if (editor->callback)
        editor->callback(editor, event, editor->userData);
}

} // namespace

extern "C" {

int wplus_initialize(void)
{
    return guarded([] {
        if (QCoreApplication::instance()) {
            if (!qobject_cast<QApplication *>(QCoreApplication::instance()))
                return fail(QStringLiteral("The host already created a non-GUI Qt application object."));
            return ok();
        }
        const QtMessageHandler previous = qInstallMessageHandler(fatalMessageHandler);
        new QApplication(g_argc, g_argv); // lives until the process ends
        qInstallMessageHandler(previous);
        return ok();
    });
}

const char *wplus_version(void)
{
    return WPLUS_VERSION;
}

const char *wplus_last_error(void)
{
    return g_lastError.c_str();
}

WPlusEditor *wplus_editor_create(void *parentWindow)
{
    WPlusEditor *created = nullptr;
    guarded([&] {
        if (!qobject_cast<QApplication *>(QCoreApplication::instance()))
            return fail(QStringLiteral("Call wplus_initialize() first."));
        auto editor = std::make_unique<WPlusEditor>();
        editor->container = std::make_unique<QWidget>();
        editor->document = new Document(editor->container.get());
        editor->view = new EditorView(editor->document, editor->container.get());
        auto *layout = new QVBoxLayout(editor->container.get());
        layout->setContentsMargins(0, 0, 0, 0);
        layout->addWidget(editor->view);

        if (parentWindow) {
            // Make the container a native child of the host's window.
            editor->foreignParent.reset(QWindow::fromWinId(reinterpret_cast<WId>(parentWindow)));
            if (!editor->foreignParent)
                return fail(QStringLiteral("The parent window cannot be used."));
            editor->container->setAttribute(Qt::WA_NativeWindow);
            editor->container->winId(); // creates the native window
            editor->container->windowHandle()->setParent(editor->foreignParent.get());
        }

        WPlusEditor *raw = editor.get();
        QObject::connect(raw->document, &Document::contentsChanged, raw->view,
                         [raw] { notify(raw, WPLUS_EVENT_CONTENTS_CHANGED); });
        QObject::connect(raw->document, &Document::modificationChanged, raw->view,
                         [raw] { notify(raw, WPLUS_EVENT_MODIFIED_CHANGED); });
        QObject::connect(raw->view, &EditorView::caretPositionChanged, raw->view,
                         [raw] { notify(raw, WPLUS_EVENT_CARET_MOVED); });
        QObject::connect(raw->view, &EditorView::zoomRequested, raw->view, [raw](int steps) {
            raw->view->setZoomPercent(raw->view->zoomPercent() + steps * EditorView::kZoomStep);
        });

        editor->container->show();
        created = editor.release();
        return ok();
    });
    return created;
}

void wplus_editor_destroy(WPlusEditor *editor)
{
    if (!editor)
        return;
    guarded([&] {
        editor->callback = nullptr;
        editor->container.reset(); // before the foreign parent window
        editor->foreignParent.reset();
        delete editor;
        return ok();
    });
}

void wplus_editor_set_geometry(WPlusEditor *editor, int x, int y, int width, int height)
{
    if (!editor)
        return;
    guarded([&] {
        // The host speaks physical pixels, Qt device-independent ones.
        const qreal ratio = editor->container->screen() ? editor->container->screen()->devicePixelRatio() : 1.0;
        editor->container->setGeometry(qRound(x / ratio), qRound(y / ratio), qRound(width / ratio),
                                       qRound(height / ratio));
        return ok();
    });
}

void wplus_editor_set_visible(WPlusEditor *editor, int visible)
{
    if (editor)
        editor->container->setVisible(visible != 0);
}

void wplus_editor_focus(WPlusEditor *editor)
{
    if (editor)
        editor->view->setFocus();
}

int wplus_editor_load(WPlusEditor *editor, const char *path)
{
    if (!editor || !path)
        return fail(QStringLiteral("Invalid argument."));
    return guarded([&] {
        QString error;
        if (!editor->document->load(QString::fromUtf8(path), &error))
            return fail(error);
        return ok();
    });
}

int wplus_editor_save(WPlusEditor *editor)
{
    if (!editor)
        return fail(QStringLiteral("Invalid argument."));
    return guarded([&] {
        QString error;
        if (!editor->document->save(&error))
            return fail(error);
        return ok();
    });
}

int wplus_editor_save_as(WPlusEditor *editor, const char *path)
{
    if (!editor || !path)
        return fail(QStringLiteral("Invalid argument."));
    return guarded([&] {
        QString error;
        if (!editor->document->saveAs(QString::fromUtf8(path), &error))
            return fail(error);
        return ok();
    });
}

int wplus_editor_set_text(WPlusEditor *editor, const char *utf8)
{
    if (!editor || !utf8)
        return fail(QStringLiteral("Invalid argument."));
    return guarded([&] {
        Document *document = editor->document;
        if (document->isReadOnly())
            return fail(document->isIndexing() ? QStringLiteral("The document is read-only while it is being indexed.")
                                               : QStringLiteral("The document is read-only."));
        document->breakUndoGroup();
        document->replace(0, document->size(), document->encodeText(QString::fromUtf8(utf8)));
        document->breakUndoGroup();
        editor->view->setSelection(0, 0);
        return ok();
    });
}

int64_t wplus_editor_get_text(WPlusEditor *editor, char *buffer, int64_t capacity)
{
    if (!editor)
        return fail(QStringLiteral("Invalid argument."));
    int64_t length = -1;
    guarded([&] {
        Document *document = editor->document;
        if (document->size() > Document::kMaxConvertedSize)
            return fail(QStringLiteral("The document is too large to be returned as text."));
        const QByteArray utf8 =
            wplus::decodeToString(document->read(0, document->size()), document->textEncoding()).toUtf8();
        length = utf8.size();
        if (buffer && capacity > 0) {
            const int64_t copied = std::min<int64_t>(length, capacity - 1);
            std::memcpy(buffer, utf8.constData(), size_t(copied));
            buffer[copied] = '\0';
        }
        return ok();
    });
    return length;
}

const char *wplus_editor_encoding(WPlusEditor *editor)
{
    if (!editor)
        return "";
    editor->encoding = wplus::encodingName(editor->document->encoding()).toStdString();
    return editor->encoding.c_str();
}

int wplus_editor_is_modified(WPlusEditor *editor)
{
    return editor && editor->document->isModified() ? 1 : 0;
}

int wplus_editor_undo(WPlusEditor *editor)
{
    if (!editor || !editor->document->canUndo())
        return -1;
    editor->view->undo();
    return 0;
}

int wplus_editor_redo(WPlusEditor *editor)
{
    if (!editor || !editor->document->canRedo())
        return -1;
    editor->view->redo();
    return 0;
}

int wplus_editor_set_option(WPlusEditor *editor, const char *name, int value)
{
    if (!editor || !name)
        return fail(QStringLiteral("Invalid argument."));
    const QByteArray option(name);
    if (option == WPLUS_OPTION_ZOOM) {
        editor->view->setZoomPercent(value);
        return ok();
    }
    EditorSettings settings = editor->view->settings();
    if (option == WPLUS_OPTION_LINE_NUMBERS)
        settings.showLineNumbers = value != 0;
    else if (option == WPLUS_OPTION_MINIMAP)
        settings.showMinimap = value != 0;
    else if (option == WPLUS_OPTION_WHITESPACE)
        settings.showWhitespace = value != 0;
    else if (option == WPLUS_OPTION_LINE_ENDINGS)
        settings.showLineEndings = value != 0;
    else if (option == WPLUS_OPTION_PAGE_GUIDE)
        settings.showPageGuide = value != 0;
    else if (option == WPLUS_OPTION_WORD_WRAP && value >= 0 && value <= 2)
        settings.wrapMode = WrapMode(value);
    else
        return fail(QStringLiteral("Unknown option or value: %1 = %2").arg(QString::fromUtf8(name)).arg(value));
    editor->view->setSettings(settings);
    return ok();
}

int wplus_editor_get_option(WPlusEditor *editor, const char *name)
{
    if (!editor || !name)
        return fail(QStringLiteral("Invalid argument."));
    const QByteArray option(name);
    const EditorSettings &settings = editor->view->settings();
    if (option == WPLUS_OPTION_ZOOM)
        return editor->view->zoomPercent();
    if (option == WPLUS_OPTION_LINE_NUMBERS)
        return settings.showLineNumbers;
    if (option == WPLUS_OPTION_MINIMAP)
        return settings.showMinimap;
    if (option == WPLUS_OPTION_WHITESPACE)
        return settings.showWhitespace;
    if (option == WPLUS_OPTION_LINE_ENDINGS)
        return settings.showLineEndings;
    if (option == WPLUS_OPTION_PAGE_GUIDE)
        return settings.showPageGuide;
    if (option == WPLUS_OPTION_WORD_WRAP)
        return int(settings.wrapMode);
    return fail(QStringLiteral("Unknown option: %1").arg(QString::fromUtf8(name)));
}

void wplus_editor_set_callback(WPlusEditor *editor, WPlusEditorCallback callback, void *userData)
{
    if (!editor)
        return;
    editor->callback = callback;
    editor->userData = userData;
}

} // extern "C"

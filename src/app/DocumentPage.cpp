#include "DocumentPage.h"

#include "core/Document.h"
#include "core/ImageTools.h"
#include "editor/BinaryAnalysis.h"
#include "editor/EditorView.h"
#include "editor/HexView.h"
#include "imageview/ImageService.h"

#include <QEvent>
#include <QHBoxLayout>
#include <QSplitter>
#include <QStackedWidget>
#include <QTabBar>
#include <QTimer>
#include <QVBoxLayout>

namespace wplus {

DocumentPage::DocumentPage(EditorView *editor, QWidget *parent)
    : QWidget(parent)
    , m_splitter(new QSplitter(Qt::Horizontal, this))
    , m_editor(editor)
{
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->addWidget(m_splitter);
    m_splitter->setChildrenCollapsible(false);
    m_splitter->addWidget(m_editor);
    setFocusProxy(m_editor);
    m_editor->installEventFilter(this);
    // The text view's caret moves the hex view's caret.
    connect(m_editor, &EditorView::caretPositionChanged, this, [this] {
        if (m_syncing || !m_hex)
            return;
        m_syncing = true;
        m_hex->setSelection(m_editor->anchorPosition(), m_editor->caretPosition());
        m_syncing = false;
    });
}

void DocumentPage::setAlternateView(QWidget *view)
{
    if (view == m_alternate)
        return;
    if (m_alternate) { // later: it may be in one of its own signals ("Show in Text")
        m_alternate->hide();
        m_alternate->deleteLater();
    }
    m_alternate = view;
    m_splitter->setVisible(!view);
    if (!view) {
        setFocusProxy(hexActive() ? static_cast<QWidget *>(m_hex) : m_editor);
        setFocusToView();
        return;
    }
    // In the place of the text and hex views (inside the splitter with a bottom panel, if any).
    if (m_vertical)
        m_vertical->insertWidget(0, view);
    else
        static_cast<QVBoxLayout *>(layout())->insertWidget(0, view, 1);
    setFocusProxy(view);
    view->setFocus();
}

void DocumentPage::setBottomPanel(QWidget *panel)
{
    if (panel == m_bottom)
        return;
    delete m_bottom;
    m_bottom = panel;
    if (!panel)
        return;
    if (!m_vertical) {
        m_vertical = new QSplitter(Qt::Vertical, this);
        m_vertical->setChildrenCollapsible(false);
        layout()->replaceWidget(m_splitter, m_vertical);
        m_vertical->addWidget(m_splitter);
    }
    m_vertical->addWidget(panel);
    const int total = std::max(200, m_vertical->height());
    m_vertical->setSizes({total * 65 / 100, total * 35 / 100});
}

DocumentPage::~DocumentPage()
{
    delete m_second; // before m_editor, which owns the document
}

void DocumentPage::setSecondEditor(EditorView *view)
{
    if (view == m_second || m_partBar)
        return;
    if (m_second) {
        const bool hadFocus = m_second->hasFocus();
        delete m_second;
        m_second = nullptr;
        m_secondFocusedLast = false;
        // The first editor goes back where the inner splitter was.
        m_splitter->replaceWidget(m_splitter->indexOf(m_textSplitter), m_editor);
        delete m_textSplitter;
        m_textSplitter = nullptr;
        applyVisibility();
        if (hadFocus)
            m_editor->setFocus();
        emit partChanged();
    }
    if (!view)
        return;
    m_textSplitter = new QSplitter(Qt::Vertical);
    m_textSplitter->setChildrenCollapsible(false);
    m_splitter->replaceWidget(m_splitter->indexOf(m_editor), m_textSplitter);
    m_textSplitter->addWidget(m_editor);
    m_second = view;
    m_textSplitter->addWidget(m_second);
    m_second->setSettings(m_settings);
    m_second->setZoomPercent(m_zoomPercent);
    m_second->setReadingView(m_mode == Mode::Reading);
    m_second->installEventFilter(this);
    const int half = std::max(1, m_textSplitter->height() / 2);
    m_textSplitter->setSizes({half, half});
    m_editor->show();
    applyVisibility();
}

void DocumentPage::setHexContextMenuBuilder(std::function<void(QMenu *, qint64)> builder)
{
    m_hexMenuBuilder = std::move(builder);
    if (m_hex)
        m_hex->setContextMenuBuilder(m_hexMenuBuilder);
}

void DocumentPage::setLabels(std::vector<HexView::Label> labels)
{
    m_labels = std::move(labels);
    if (m_hex)
        m_hex->setLabels(m_labels);
}

HexView *DocumentPage::ensureHex()
{
    if (m_hex)
        return m_hex;
    m_hex = new HexView(m_editor->document(), m_splitter);
    m_hex->setTheme(m_editor->theme()); // the window's theme
    m_hex->setSettings(m_settings);
    m_hex->setOverwriteMode(m_settings.hex.startInOverwrite);
    m_hex->setZoomPercent(m_zoomPercent);
    m_hex->installEventFilter(this);
    m_hex->setBinaryAnalysis(m_binary);
    m_hex->setLabels(m_labels);
    m_hex->setSelection(m_editor->anchorPosition(), m_editor->caretPosition());
    m_hex->setContextMenuBuilder(m_hexMenuBuilder);
    connect(m_hex, &HexView::caretPositionChanged, this, [this] {
        if (!m_syncing) {
            m_syncing = true;
            m_editor->setSelection(m_hex->anchorPosition(), m_hex->caretPosition());
            m_syncing = false;
        }
        emit hexCaretChanged();
    });
    connect(m_hex, &HexView::zoomRequested, this, &DocumentPage::zoomRequested);
    connect(m_hex, &HexView::overwriteModeChanged, this, &DocumentPage::hexModeChanged);
    connect(m_hex, &HexView::goToRequested, this, &DocumentPage::goToRequested);
    m_splitter->addWidget(m_hex);
    return m_hex;
}

void DocumentPage::setMode(Mode mode)
{
    if (mode == m_mode)
        return;
    m_mode = mode;
    if (hexShown())
        ensureHex();
    m_editor->setReadingView(mode == Mode::Reading);
    if (m_second)
        m_second->setReadingView(mode == Mode::Reading);
    applyVisibility();
    if (mode == Mode::Split) {
        const int half = std::max(1, m_splitter->width() / 2);
        m_splitter->setSizes({half, half});
    }
    m_hexFocusedLast = mode == Mode::Hex || (mode == Mode::Split && m_hexFocusedLast);
    setFocusProxy(mode == Mode::Hex ? static_cast<QWidget *>(m_hex) : m_editor);
    setFocusToView();
    emit modeChanged();
}

bool DocumentPage::hexActive() const
{
    return m_mode == Mode::Hex || (m_mode == Mode::Split && m_hexFocusedLast);
}

void DocumentPage::applyVisibility()
{
    const bool only = graphicShown() && m_graphicMode == Graphic::Only;
    // The text side: the editor, or both halves of a split editor.
    (m_textSplitter ? static_cast<QWidget *>(m_textSplitter) : m_editor)->setVisible(!only && m_mode != Mode::Hex);
    if (m_hex)
        m_hex->setVisible(!only && hexShown());
    if (m_graphic)
        m_graphic->setVisible(graphicShown());
}

void DocumentPage::setGraphicView(ImageView *view)
{
    if (view == m_graphic)
        return;
    delete m_graphic;
    m_graphic = view;
    m_graphicStale = true;
    if (!view) {
        m_graphicMode = Graphic::Off;
        applyVisibility();
        emit graphicChanged();
        return;
    }
    m_splitter->addWidget(view);
    view->setVisible(false);
    if (!m_graphicTimer) {
        // Edits and reloads: the picture is decoded again a little later (one decoding per pause).
        m_graphicTimer = new QTimer(this);
        m_graphicTimer->setSingleShot(true);
        m_graphicTimer->setInterval(300);
        connect(m_graphicTimer, &QTimer::timeout, this, &DocumentPage::refreshGraphic);
        connect(m_editor->document(), &Document::contentsChanged, this, [this] {
            m_graphicStale = true;
            if (graphicShown() && m_editor->document()->size() <= kGraphicLiveLimit)
                m_graphicTimer->start();
        });
    }
    applyVisibility();
}

void DocumentPage::setGraphicMode(Graphic mode)
{
    if (!m_graphic)
        mode = Graphic::Off;
    if (mode == m_graphicMode)
        return;
    m_graphicMode = mode;
    applyVisibility();
    if (graphicShown()) {
        if (m_graphicStale)
            refreshGraphic();
        if (mode == Graphic::Beside) {
            int shown = 0;
            for (int i = 0; i < m_splitter->count(); ++i)
                shown += m_splitter->widget(i)->isVisibleTo(this) ? 1 : 0;
            QList<int> even;
            for (int i = 0; i < m_splitter->count(); ++i)
                even << (m_splitter->widget(i)->isVisibleTo(this) ? std::max(1, m_splitter->width() / std::max(1, shown)) : 0);
            m_splitter->setSizes(even);
        }
        setFocusProxy(mode == Graphic::Only ? static_cast<QWidget *>(m_graphic) : (hexActive() ? static_cast<QWidget *>(m_hex) : m_editor));
        if (mode == Graphic::Only)
            m_graphic->setFocus();
    } else {
        setFocusProxy(hexActive() ? static_cast<QWidget *>(m_hex) : m_editor);
        setFocusToView();
    }
    emit graphicChanged();
}

void DocumentPage::refreshGraphic()
{
    if (!m_graphic)
        return;
    if (m_graphicTimer)
        m_graphicTimer->stop();
    Document *document = m_editor->document();
    QString error;
    // Videos are played from their file (FFmpeg reads it); edits show once saved.
    const bool video = !document->filePath().isEmpty()
                       && detectMedia(document->read(0, 8192), document->filePath()) == MediaKind::Video;
    // A large file still being indexed is read from disk as it is; the view shows what decodes.
    if (video ? m_graphic->showFile(document->filePath(), &error)
              : m_graphic->showBytes(document->read(0, std::min(document->size(), kGraphicLiveLimit)), document->filePath(), &error))
        error.clear();
    else if (error.isEmpty())
        error = video ? tr("The video could not be played (it needs FFmpeg).") : tr("The picture could not be decoded.");
    m_graphicError = error;
    m_graphicStale = false;
    emit graphicChanged();
}

QString DocumentPage::graphicKey(Graphic mode)
{
    switch (mode) {
    case Graphic::Only:
        return QStringLiteral("only");
    case Graphic::Beside:
        return QStringLiteral("beside");
    case Graphic::Off:
        break;
    }
    return {};
}

DocumentPage::Graphic DocumentPage::graphicFromKey(const QString &key)
{
    if (key == QLatin1String("only"))
        return Graphic::Only;
    if (key == QLatin1String("beside"))
        return Graphic::Beside;
    return Graphic::Off;
}

void DocumentPage::setFocusToView()
{
    if (m_graphicMode == Graphic::Only && m_graphic) {
        m_graphic->setFocus();
        return;
    }
    if (hexActive() && m_hex && activeEditor() == m_editor)
        m_hex->setFocus();
    else
        activeEditor()->setFocus();
}

void DocumentPage::setBinaryFormat(BinaryFormat *format)
{
    if (!format && !m_binary)
        return;
    ensureBinary()->setFormat(format);
}

BinaryAnalysis *DocumentPage::ensureBinary()
{
    if (!m_binary) {
        m_binary = new BinaryAnalysis(m_editor->document(), this);
        m_editor->setBinaryAnalysis(m_binary);
        if (m_hex)
            m_hex->setBinaryAnalysis(m_binary);
        connect(m_binary, &BinaryAnalysis::changed, this, &DocumentPage::hexCaretChanged); // the status bar follows
    }
    return m_binary;
}

void DocumentPage::setStructures(std::vector<AppliedStructure> structures, std::vector<BinaryAnalysis::Overlay> overlays)
{
    m_structuresDecided = true;
    m_structures = std::move(structures);
    if (overlays.empty() && !m_binary)
        return;
    ensureBinary()->setOverlays(std::move(overlays));
}

void DocumentPage::setParts(const std::vector<Part> &parts)
{
    if (m_partBar || parts.empty())
        return; // set once
    m_parts = parts;
    auto *layout = static_cast<QVBoxLayout *>(this->layout());
    layout->removeWidget(m_splitter);
    auto *bar = new QWidget(this);
    bar->setObjectName(QStringLiteral("callPartBar"));
    auto *barLayout = new QHBoxLayout(bar);
    barLayout->setContentsMargins(0, 0, 4, 0);
    barLayout->setSpacing(4);
    m_partBar = new QTabBar(bar);
    m_partBar->setObjectName(QStringLiteral("callParts"));
    m_partBar->setDocumentMode(true);
    m_partBar->setExpanding(false);
    m_partBar->setDrawBase(false);
    barLayout->addWidget(m_partBar);
    barLayout->addStretch(1);
    m_partButtons = new QHBoxLayout;
    m_partButtons->setSpacing(4);
    barLayout->addLayout(m_partButtons);
    m_partStack = new QStackedWidget(this);
    for (Part &part : m_parts) {
        m_partBar->addTab(part.title);
        m_partTitles << part.title;
        if (!part.view) {
            m_partStack->addWidget(m_splitter);
            continue;
        }
        part.view->setParent(m_partStack);
        part.view->setSettings(m_settings);
        part.view->setZoomPercent(m_zoomPercent);
        m_partStack->addWidget(part.view);
    }
    layout->addWidget(bar);
    layout->addWidget(m_partStack, 1);
    connect(m_partBar, &QTabBar::currentChanged, this, [this](int index) {
        m_partStack->setCurrentIndex(index);
        setFocusProxy(index >= 0 && m_parts[size_t(index)].view ? static_cast<QWidget *>(m_parts[size_t(index)].view) : m_editor);
        emit partChanged();
    });
    m_partStack->setCurrentIndex(0);
}

QStringList DocumentPage::partIds() const
{
    QStringList ids;
    for (const Part &part : m_parts)
        ids << part.id;
    return ids;
}

QString DocumentPage::currentPart() const
{
    return m_partBar && m_partBar->currentIndex() >= 0 ? m_parts[size_t(m_partBar->currentIndex())].id : QString();
}

void DocumentPage::setCurrentPart(const QString &id)
{
    const int index = int(partIds().indexOf(id));
    if (m_partBar && index >= 0)
        m_partBar->setCurrentIndex(index);
}

EditorView *DocumentPage::partView(const QString &id) const
{
    for (const Part &part : m_parts)
        if (part.id == id)
            return part.view ? part.view : m_editor;
    return nullptr;
}

EditorView *DocumentPage::activeEditor() const
{
    if (!m_partBar || m_partBar->currentIndex() < 0)
        return m_second && m_secondFocusedLast ? m_second : m_editor; // the half used last
    const Part &part = m_parts[size_t(m_partBar->currentIndex())];
    return part.view ? part.view : m_editor;
}

void DocumentPage::setPartMarked(const QString &id, bool marked)
{
    const int index = int(partIds().indexOf(id));
    if (m_partBar && index >= 0)
        m_partBar->setTabText(index, m_partTitles.value(index) + (marked ? QStringLiteral(" *") : QString()));
}

void DocumentPage::addPartButton(QWidget *button)
{
    if (m_partButtons)
        m_partButtons->addWidget(button);
}

void DocumentPage::setSettings(const EditorSettings &settings, int zoomPercent)
{
    m_settings = settings;
    m_zoomPercent = zoomPercent;
    if (m_second) {
        m_second->setSettings(settings);
        m_second->setZoomPercent(zoomPercent);
    }
    for (const Part &part : m_parts) {
        if (part.view) {
            part.view->setSettings(settings);
            part.view->setZoomPercent(zoomPercent);
        }
    }
    if (m_hex) {
        m_hex->setSettings(settings);
        m_hex->setZoomPercent(zoomPercent);
    }
}

bool DocumentPage::eventFilter(QObject *watched, QEvent *event)
{
    if (event->type() == QEvent::FocusIn && m_second && (watched == m_editor || watched == m_second)) {
        const bool second = watched == m_second;
        if (second != m_secondFocusedLast) {
            m_secondFocusedLast = second;
            emit partChanged(); // the window follows the half in use
        }
    }
    if (event->type() == QEvent::FocusIn) {
        const bool hex = watched == m_hex;
        if (hex != m_hexFocusedLast) {
            m_hexFocusedLast = hex;
            emit modeChanged(); // the window follows the active view (status bar, inspector)
        }
    }
    return QWidget::eventFilter(watched, event);
}

DocumentPage *DocumentPage::of(const EditorView *editor)
{
    for (QObject *parent = editor ? editor->parent() : nullptr; parent; parent = parent->parent()) {
        if (auto *page = qobject_cast<DocumentPage *>(parent))
            return page;
    }
    return nullptr;
}

QString DocumentPage::modeKey(Mode mode)
{
    switch (mode) {
    case Mode::Hex:
        return QStringLiteral("hex");
    case Mode::Split:
        return QStringLiteral("split");
    case Mode::Reading:
        return QStringLiteral("reading");
    case Mode::Text:
        break;
    }
    return QStringLiteral("text");
}

DocumentPage::Mode DocumentPage::modeFromKey(const QString &key)
{
    if (key == QLatin1String("hex"))
        return Mode::Hex;
    if (key == QLatin1String("split"))
        return Mode::Split;
    if (key == QLatin1String("reading"))
        return Mode::Reading;
    return Mode::Text;
}

} // namespace wplus

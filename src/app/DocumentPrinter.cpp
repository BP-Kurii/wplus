#include "DocumentPrinter.h"

#include "core/Document.h"
#include "editor/EditorView.h"
#include "editor/ImageCache.h"

#include <QCoreApplication>
#include <QGuiApplication>
#include <QElapsedTimer>
#include <QFontMetricsF>
#include <QLocale>
#include <QPagedPaintDevice>
#include <QPainter>
#include <QScrollBar>

#include <wplus/PluginApi.h>

#include <algorithm>
#include <cmath>

namespace wplus {

namespace {

qreal millimeters(int mm, const QPaintDevice &device)
{
    return mm * device.logicalDpiY() / 25.4;
}

} // namespace

DocumentPrinter::DocumentPrinter(Source source, PrintSettings settings)
    : m_source(std::move(source))
    , m_settings(std::move(settings))
    , m_now(QDateTime::currentDateTime())
{
}

DocumentPrinter::~DocumentPrinter() = default;

QString DocumentPrinter::expand(const QString &text, const QString &fileName, const QString &filePath, int page, int pages,
                                const QDateTime &now)
{
    QString result;
    for (qsizetype i = 0; i < text.size(); ++i) {
        if (text.at(i) != QLatin1Char('&') || i + 1 >= text.size()) {
            result += text.at(i);
            continue;
        }
        switch (text.at(++i).unicode()) {
        case 'f': result += fileName; break;
        case 'F': result += filePath; break;
        case 'p': result += QString::number(page); break;
        case 'P': result += QString::number(pages); break;
        case 'd': result += QLocale().toString(now.date(), QLocale::ShortFormat); break;
        case 't': result += QLocale().toString(now.time(), QLocale::ShortFormat); break;
        case '&': result += QLatin1Char('&'); break;
        default: result += QLatin1Char('&') + text.at(i);
        }
    }
    return result;
}

EditorTheme DocumentPrinter::paperTheme(const PrintSettings &settings)
{
    EditorTheme theme;
    theme.gutterBackground = theme.background;
    if (!settings.colors) {
        for (QColor *color : {&theme.key, &theme.string, &theme.number, &theme.boolean, &theme.null, &theme.punctuation,
                              &theme.comment, &theme.section, &theme.tag, &theme.attribute, &theme.invalid, &theme.heading,
                              &theme.keyword, &theme.type, &theme.builtin, &theme.variable, &theme.directive, &theme.label,
                              &theme.operatorColor, &theme.link, &theme.markup, &theme.quote, &theme.code, &theme.bracket})
            *color = theme.text;
        for (QColor &color : theme.bracketDepth)
            color = theme.text;
    }
    if (!settings.highlights)
        for (QColor &color : theme.highlight)
            color = theme.background;
    if (!settings.bookmarks)
        theme.bookmark = theme.background;
    // Notes are not printed (their column is not either); markers are, in their own colors.
    theme.note = theme.background;
    theme.noteBackground = theme.background;
    return theme;
}

int DocumentPrinter::layout(QPaintDevice &device)
{
    m_pages.clear();
    Document *document = m_source.document;
    if (!document || document->size() > kMaxBytes)
        return 0;

    // Header, footer and the body between them, in device units.
    const QRectF page(0, 0, device.width(), device.height());
    const QRectF content = page.adjusted(millimeters(m_settings.marginLeft, device), millimeters(m_settings.marginTop, device),
                                         -millimeters(m_settings.marginRight, device), -millimeters(m_settings.marginBottom, device));
    m_bandFont = QGuiApplication::font(); // the user interface's font, a little smaller than the text
    m_bandFont.setPointSizeF(std::max(6.0, m_settings.fontPointSize - 0.5));
    const qreal bandHeight = QFontMetricsF(m_bandFont, &device).lineSpacing();
    const bool header = !(m_settings.headerLeft + m_settings.headerCenter + m_settings.headerRight).trimmed().isEmpty();
    const bool footer = !(m_settings.footerLeft + m_settings.footerCenter + m_settings.footerRight).trimmed().isEmpty();
    m_header = header ? QRectF(content.left(), content.top(), content.width(), bandHeight) : QRectF();
    m_footer = footer ? QRectF(content.left(), content.bottom() - bandHeight, content.width(), bandHeight) : QRectF();
    m_body = content.adjusted(0, header ? bandHeight * 1.8 : 0, 0, footer ? -bandHeight * 1.8 : 0);

    // An editor of its own for the paper: as wide as the body, the text as it is shown.
    EditorSettings settings = m_source.editor;
    settings.fontPointSize = m_settings.fontPointSize;
    settings.showLineNumbers = m_settings.lineNumbers;
    settings.showChangeBar = false;
    settings.showMinimap = false;
    settings.showPageGuide = false;
    settings.highlightCurrentLine = false;
    settings.highlightOccurrences = false;
    settings.highlightBlock = false;
    settings.showInlayHints = false;
    settings.showHints = false;
    // Spaces, tabs and line endings take their room but are not marked on paper (user, 2026-11-14).
    settings.showWhitespace = false;
    settings.showLineEndings = false;
    settings.wrapMode = WrapMode::WindowWidth;
    m_view = std::make_unique<EditorView>(document);
    m_view->setAttribute(Qt::WA_DontShowOnScreen);
    m_view->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_view->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_view->setFrameShape(QFrame::NoFrame);
    m_view->setSettings(settings);
    m_view->setTheme(paperTheme(m_settings));
    m_view->setFormat(const_cast<FormatPlugin *>(m_source.format));
    if (m_source.languageFormats)
        m_view->setLanguageFormats(m_source.languageFormats);
    m_view->setPrinting(true);
    // The view works in its own pixels (96 per inch on a normal screen); the painter scales.
    m_scale = device.logicalDpiX() / qreal(std::max(1, m_view->logicalDpiX()));
    const int width = std::max(100, int(m_body.width() / m_scale));
    const int height = std::max(50, int(m_body.height() / m_scale));
    m_view->resize(width, height);
    m_view->show(); // not on screen; lets the scroll area lay out its viewport
    m_view->setSelection(std::clamp<qint64>(m_source.start, 0, document->size()), std::clamp<qint64>(m_source.start, 0, document->size()));

    // The range: whole lines.
    const qint64 start = std::clamp<qint64>(m_source.start, 0, document->size());
    const qint64 end = m_source.end < 0 ? document->size() : std::clamp<qint64>(m_source.end, start, document->size());
    const qint64 firstLine = std::max<qint64>(0, document->lineOfOffset(start));
    const qint64 from = document->lineStart(firstLine);

    // Images change the height of their rows: wait for them (a few seconds at most).
    m_view->requestImages(from, std::max(end, from + 1));
    QElapsedTimer waiting;
    waiting.start();
    while (ImageCache::instance().isLoading() && waiting.elapsed() < 5000)
        QCoreApplication::processEvents(QEventLoop::ExcludeUserInputEvents, 50);
    QCoreApplication::processEvents(QEventLoop::ExcludeUserInputEvents); // the views take the images

    EditorView::PrintPosition position{from, 0, 0};
    while (position.start >= 0 && m_pages.size() < 100000) {
        const EditorView::PrintPosition next = m_view->nextPrintPage(position, height, std::max(end, from + 1), m_settings.formFeedBreaks);
        m_pages.push_back({position.start, position.row, next.height});
        if (next.start >= 0 && next.start == position.start && next.row == position.row)
            break; // no progress (cannot happen; guards against a loop)
        position = next;
    }
    return int(m_pages.size());
}

void DocumentPrinter::paintPage(QPainter &painter, int page) const
{
    if (page < 0 || page >= int(m_pages.size()) || !m_view)
        return;
    const int pages = int(m_pages.size());
    const QColor grey = QColor::fromRgb(0x606060);
    painter.save();
    painter.setFont(m_bandFont);
    const auto band = [&](const QRectF &rect, const QString &left, const QString &center, const QString &right, bool lineBelow) {
        if (rect.isNull())
            return;
        painter.setPen(grey);
        const auto text = [&](const QString &part) {
            return expand(part, m_source.fileName, m_source.filePath, page + 1, pages, m_now);
        };
        painter.drawText(rect, Qt::AlignLeft | Qt::AlignVCenter, text(left));
        painter.drawText(rect, Qt::AlignHCenter | Qt::AlignVCenter, text(center));
        painter.drawText(rect, Qt::AlignRight | Qt::AlignVCenter, text(right));
        const qreal gap = rect.height() * 0.4;
        const qreal y = lineBelow ? rect.bottom() + gap : rect.top() - gap;
        painter.setPen(QPen(QColor::fromRgb(0xB0B0B0), 0));
        painter.drawLine(QPointF(rect.left(), y), QPointF(rect.right(), y));
    };
    band(m_header, m_settings.headerLeft, m_settings.headerCenter, m_settings.headerRight, true);
    band(m_footer, m_settings.footerLeft, m_settings.footerCenter, m_settings.footerRight, false);
    painter.restore();

    // The text of the page: the editor renders it, scaled from its pixels to the device.
    const Page &part = m_pages[size_t(page)];
    m_view->showForPrinting({part.start, part.row, 0});
    painter.save();
    painter.translate(m_body.topLeft());
    painter.scale(m_scale, m_scale);
    const QRect area(0, 0, m_view->viewport()->width(), part.height);
    painter.setClipRect(area);
    m_view->viewport()->render(&painter, QPoint(), QRegion(area), QWidget::DrawChildren);
    painter.restore();
}

bool DocumentPrinter::print(QPagedPaintDevice &device, const std::function<bool(int, int)> &progress)
{
    device.setPageMargins(QMarginsF(0, 0, 0, 0)); // the settings' margins are applied here
    const int pages = layout(device);
    if (pages == 0)
        return false;
    QPainter painter;
    if (!painter.begin(&device))
        return false;
    for (int page = 0; page < pages; ++page) {
        if (progress && !progress(page, pages))
            break;
        if (page > 0)
            device.newPage();
        paintPage(painter, page);
    }
    painter.end();
    return true;
}

std::vector<qint64> DocumentPrinter::pageLinesForTests() const
{
    std::vector<qint64> lines;
    for (const Page &page : m_pages)
        lines.push_back(m_source.document->lineOfOffset(page.start) + 1);
    return lines;
}

} // namespace wplus

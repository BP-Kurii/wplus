#pragma once

#include "PrintSettings.h"

#include "editor/EditorSettings.h"
#include "editor/EditorTheme.h"

#include <QDateTime>
#include <QFont>
#include <QRectF>

#include <functional>
#include <memory>
#include <vector>

class QPainter;
class QPaintDevice;
class QPagedPaintDevice;

namespace wplus {

class Document;
class EditorView;
class FormatPlugin;

// Prints a document as the editor shows it: an editor of its own, as wide as the
// page and without caret, minimap or current line, renders the text page by page, so Markdown
// keeps its headings, checkboxes, lists, images and tables and formatted JSON stays
// formatted. Around it: margins, header and footer. Text stays text (vector output in PDF).
class DocumentPrinter
{
public:
    struct Source
    {
        Document *document = nullptr;
        const FormatPlugin *format = nullptr; // the document's format (may be null)
        EditorSettings editor;                // the editor's settings (rendered view, tab width ...)
        std::function<FormatPlugin *(const QString &)> languageFormats; // code blocks in their language
        qint64 start = 0;                     // the range to print (a selection): whole lines
        qint64 end = -1;                      // -1: to the end
        QString fileName;                     // &f
        QString filePath;                     // &F
    };

    DocumentPrinter(Source source, PrintSettings settings);
    ~DocumentPrinter();

    // Lays out for a page of this device (whose own margins are 0) and returns the number of
    // pages. Waits (up to a few seconds) for the images the text shows.
    int layout(QPaintDevice &device);
    int pageCount() const { return int(m_pages.size()); }
    // Paints page `page` (0-based) with a painter on the same kind of device.
    void paintPage(QPainter &painter, int page) const;
    // Lays out and prints every page. `progress(page, pages)` may return false to stop.
    bool print(QPagedPaintDevice &device, const std::function<bool(int, int)> &progress = {});

    // Header/footer text with its placeholders filled in.
    static QString expand(const QString &text, const QString &fileName, const QString &filePath, int page, int pages,
                          const QDateTime &now = QDateTime::currentDateTime());
    // The first line (1-based) of each page, for tests.
    std::vector<qint64> pageLinesForTests() const;
    // The editor used for printing (tests look at its settings).
    const EditorView *view() const { return m_view.get(); }

    // Documents above this size are not printed (there is no sense in thousands of pages).
    static constexpr qint64 kMaxBytes = 64 * 1024 * 1024;

    // The editor's colors for paper: white gutter; without syntax colors all text black;
    // highlights and bookmarks only if wanted.
    static EditorTheme paperTheme(const PrintSettings &settings);

private:
    struct Page
    {
        qint64 start = 0;
        int row = 0;
        int height = 0;
    };

    Source m_source;
    PrintSettings m_settings;
    std::unique_ptr<EditorView> m_view;
    std::vector<Page> m_pages;
    QRectF m_body;   // device units
    QRectF m_header;
    QRectF m_footer;
    qreal m_scale = 1; // device units per view pixel
    QFont m_bandFont;
    QDateTime m_now;
};

} // namespace wplus

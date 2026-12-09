#pragma once

#include <QString>

#include <functional>

namespace wplus {

class FormatPlugin;
class FormatRegistry;

// File > Export as HTML: a self-contained page (its style sheet inside; light or dark
// as the reader's system is, with the colors of w+'s light and dark themes).
// - Source: the text with the editor's colors (each token a class), optionally line numbers.
// - Rendered: what a format's HtmlExporter writes (Markdown), its code blocks in the colors of
//   their language, images as they are or embedded.
namespace HtmlPage {

struct Options
{
    bool rendered = false;        // the format's own HTML (Markdown) instead of the source
    bool lineNumbers = false;     // source
    bool tableOfContents = false; // rendered
    bool embedImages = false;     // rendered: images as data: URIs (one file to pass on)
};

// The whole page for `text` (UTF-8) of a document named `fileName` in `directory` (for images).
QString build(const QByteArray &text, FormatPlugin *format, const FormatRegistry *formats, const Options &options,
              const QString &fileName, const QString &directory);

// The text of one block in the colors of `format` (spans with the token classes), escaped.
QString highlight(const QString &text, FormatPlugin *format);
// The format for a code block's language ("js", "json", "bash" ...), or nullptr.
FormatPlugin *formatForLanguage(const FormatRegistry *formats, const QString &language);
// A local image as a data: URI (at most 20 MB), or empty (a URL, missing, too large).
QString dataUri(const QString &source, const QString &directory);

} // namespace HtmlPage

} // namespace wplus

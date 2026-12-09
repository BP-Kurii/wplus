#pragma once

#include <wplus/PluginApi.h>

#include <QString>

namespace wplus {

// Markdown as HTML (File > Export as HTML): CommonMark blocks and inlines as GitHub
// writes them, with its extensions (tables, task lists, strikethrough, autolinks, footnotes,
// emoji shortcodes) and [TOC]. Headings get GitHub's ids. Raw HTML stays as written.
// Not supported: link reference definitions over several lines, lazy continuation inside
// nested containers, and the finer points of the emphasis rules.
HtmlExport markdownToHtml(QByteArrayView text, const HtmlExportRequest &request);

// Emoji shortcodes such as :smile: (MarkdownPlugin.cpp); empty if unknown.
QString markdownEmoji(QByteArrayView name);

class MarkdownHtmlExporter : public HtmlExporter
{
public:
    HtmlExport toHtml(QByteArrayView text, const HtmlExportRequest &request) const override { return markdownToHtml(text, request); }
};

} // namespace wplus

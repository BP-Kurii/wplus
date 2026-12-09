#pragma once

#include <QString>

namespace wplus {

// How documents are printed and exported as PDF (Preferences > Print). Header and footer
// have a left, a centered and a right part; placeholders: &f file name, &F full path,
// &p page, &P pages, &d date, &t time, && an ampersand.
struct PrintSettings
{
    int marginTop = 15; // millimeters from the paper's edge
    int marginBottom = 15;
    int marginLeft = 15;
    int marginRight = 15;
    QString headerLeft = QStringLiteral("&f");
    QString headerCenter;
    QString headerRight = QStringLiteral("&d");
    QString footerLeft;
    QString footerCenter = QStringLiteral("&p / &P");
    QString footerRight;
    bool lineNumbers = true;
    bool colors = true;      // syntax colors (otherwise black text)
    bool highlights = true;  // the highlights of Edit > Highlight, as backgrounds
    bool bookmarks = true;   // a mark in front of bookmarked lines
    bool formFeedBreaks = true; // a form feed (\f) starts a new page
    double fontPointSize = 9;   // the editor's font family at this size
    QString pdfPageSize = QStringLiteral("A4"); // A4, A3, A5, Letter, Legal (PDF export)

    bool operator==(const PrintSettings &) const = default;
};

} // namespace wplus

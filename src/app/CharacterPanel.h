#pragma once

#include "core/Encoding.h"

#include <QWidget>

class QComboBox;
class QLabel;
class QLineEdit;
class QTableWidget;
class QTabWidget;

namespace wplus {

// Edit → Character Table, like Notepad++'s "ASCII codes insertion panel":
// - the characters 0-255 of the document's encoding with decimal, hex, the character, the
//   name of control characters and the HTML entity;
// - Unicode blocks (arrows, math, currency, box drawing, ...) as a grid with a search by
//   code point ("U+20AC", "20ac", "#8364"), entity ("&euro;") or the character itself.
// A double click (or Enter) inserts the character at the cursor.
class CharacterPanel : public QWidget
{
    Q_OBJECT

public:
    explicit CharacterPanel(QWidget *parent = nullptr);

    // The code page of the current document (UTF-8 shows U+0000-U+00FF).
    void setEncoding(Encoding encoding);
    QTableWidget *codePageTable() const { return m_codePage; }
    QTableWidget *unicodeGrid() const { return m_grid; }
    QComboBox *blocks() const { return m_blocks; }
    QLineEdit *searchField() const { return m_search; }
    // Shows the block of a code point and selects it; false if `text` names none.
    bool find(const QString &text);

    // "NUL", "SOH", ... for 0-32 and 127, else empty.
    static QString controlName(char32_t codePoint);
    // "&amp;", "&euro;", ... or "&#N;".
    static QString htmlEntity(char32_t codePoint);
    // The code point `text` stands for (see find()), or 0.
    static char32_t parseCodePoint(const QString &text);

signals:
    void insertRequested(const QString &text);

private:
    void fillCodePage();
    void showBlock(int index);
    void showRange(char32_t first, char32_t last);
    static QString describe(char32_t codePoint);

    QTabWidget *m_tabs;
    QTableWidget *m_codePage;
    QComboBox *m_blocks;
    QLineEdit *m_search;
    QTableWidget *m_grid;
    QLabel *m_info;
    Encoding m_encoding = Encoding::Utf8;
    char32_t m_gridFirst = 0;
};

} // namespace wplus

#pragma once

#include "core/ExecutableMap.h"

#include <QDialog>

#include <optional>

class QLabel;
class QLineEdit;
class QPushButton;
class QRadioButton;

namespace wplus {

// Search → Go To (Ctrl+G): a line, an absolute character position or a byte
// offset, with the totals of the document. Counting the characters of a huge document can
// take a moment; until then the dialog shows "…". In program files (PE, ELF, Mach-O) also a
// virtual address or an RVA, mapped to the file offset through the sections.
class GoToDialog : public QDialog
{
    Q_OBJECT

public:
    enum class Target { Line, Character, Offset, Address, Rva };

    struct Totals
    {
        qint64 lines = -1;      // -1: still being indexed
        qint64 characters = -1; // -1: still being counted
        qint64 bytes = 0;
    };
    struct Position
    {
        qint64 line = 1;      // 1-based, -1: not known yet
        qint64 character = 0; // characters before the caret, -1: not known yet
        qint64 offset = 0;
    };

    explicit GoToDialog(QWidget *parent = nullptr);

    void setup(Target target, const Totals &totals, const Position &current);
    // The counted characters (and the caret's character position) arrive later.
    void setCharacters(qint64 total, qint64 current);
    // A program file: offers its addresses (RVAs for PE only) and shows the caret's. Call
    // before setup().
    void setExecutable(const std::optional<ExecutableMap> &map);

    Target target() const;
    void setTarget(Target target);
    void setText(const QString &text);
    // The value typed, if it is valid for the target and within the document; for Address
    // and Rva the file offset it maps to.
    std::optional<qint64> value() const;

private:
    void update();
    QRadioButton *button(Target target) const;
    QString caretText() const;

    QRadioButton *m_line;
    QRadioButton *m_character;
    QRadioButton *m_offset;
    QRadioButton *m_address;
    QRadioButton *m_rva;
    QLineEdit *m_value;
    QLabel *m_range;
    QLabel *m_totals;
    QLabel *m_caret;
    QPushButton *m_go;
    Totals m_totalsValue;
    Position m_current;
    std::optional<ExecutableMap> m_map;
};

} // namespace wplus

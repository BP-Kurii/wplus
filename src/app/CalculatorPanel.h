#pragma once

#include "core/Calculator.h"

#include <QWidget>

#include <functional>

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QPushButton;
class QTreeWidget;

namespace wplus {

class BitGrid;

// Tools > Calculator: a programmer's calculator as a right dock. C expressions (the
// template interpreter's), the result in hex, decimal, octal, binary, characters and as
// float/double bits, a width of 8-64 bits signed or not, the bits to click, a history, variables
// (`ans`, the user's "x = ..." and what the window gives: cur, sel, size, ...). It can go to the
// result as an offset or insert it into the document.
class CalculatorPanel : public QWidget
{
    Q_OBJECT

public:
    explicit CalculatorPanel(QWidget *parent = nullptr);

    // The window's variables and file for each evaluation.
    void setContextProvider(std::function<Calculator::Context()> provider) { m_provider = std::move(provider); }
    // Puts text at the input's cursor (F8: the selection) and evaluates.
    void insertInput(const QString &text);
    void setInput(const QString &text);
    void setWidth(int bits); // 8, 16, 32, 64
    // Evaluates the input; `remember`: into the history and `ans` (Enter).
    void evaluate(bool remember = false);
    // An expression with the panel's variables and the window's (Shift+F8 on a selection).
    Calculator::Result evaluateText(const QString &text) const;

    QLineEdit *input() const { return m_input; }
    QTreeWidget *results() const { return m_results; }
    QLabel *message() const { return m_message; }
    QListWidget *history() const { return m_history; }
    const Calculator::Result &result() const { return m_result; }
    // The result as `width` bits (what the rows show).
    quint64 bits() const;
    int width() const;
    bool isSigned() const;

signals:
    void goToRequested(qint64 offset);
    // Text for a text editor, bytes (in the inspector's byte order: the window decides) for hex.
    void insertRequested(const QString &text, quint64 bits, int width);

private:
    void display(const Calculator::Result &result);
    void copyRow(int row);
    bool eventFilter(QObject *watched, QEvent *event) override;

    std::function<Calculator::Context()> m_provider;
    QLineEdit *m_input;
    QComboBox *m_width;
    QCheckBox *m_signed;
    QTreeWidget *m_results;
    BitGrid *m_bitGrid;
    QLabel *m_message;
    QPushButton *m_goTo;
    QPushButton *m_insert;
    QListWidget *m_history;
    QHash<QString, TemplateValue> m_variables; // ans and the user's
    Calculator::Result m_result;
    int m_historyIndex = -1;
};

} // namespace wplus

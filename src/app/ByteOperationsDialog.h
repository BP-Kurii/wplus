#pragma once

#include "core/ByteOps.h"

#include <QDialog>

class QCheckBox;
class QComboBox;
class QDialogButtonBox;
class QLabel;
class QLineEdit;
class QSpinBox;

namespace wplus {

// Edit > Byte Operations... in the hex view: an operation on the selected bytes (or the
// whole file), or bytes inserted at the caret. The window applies it as one undo step.
class ByteOperationsDialog : public QDialog
{
    Q_OBJECT

public:
    // `selected`: bytes the operation works on (the selection or the whole file).
    ByteOperationsDialog(qint64 selected, bool wholeFile, QWidget *parent = nullptr);

    bool inserts() const; // "Insert Bytes": `insertBytes()` at the caret instead of an operation
    ByteOps::Options options() const;
    QByteArray insertBytes() const;

private:
    void update();

    QComboBox *m_op;
    QLineEdit *m_operand;
    QLineEdit *m_pattern;
    QSpinBox *m_count;
    QComboBox *m_unit;
    QComboBox *m_order;
    QCheckBox *m_signed;
    QLabel *m_scope;
    QLabel *m_error;
    QDialogButtonBox *m_buttons;
    qint64 m_selected;
    bool m_wholeFile;
};

} // namespace wplus

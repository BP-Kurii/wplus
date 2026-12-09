#pragma once

#include "core/BinaryText.h"

#include <QDialog>

class QCheckBox;
class QComboBox;
class QDialogButtonBox;
class QLabel;
class QLineEdit;
class QSpinBox;

namespace wplus {

// What to export: given by the dialog or by tests (`MainWindow::exportBinaryText`).
struct BinaryTextExport
{
    BinaryText::Kind kind = BinaryText::Kind::IntelHex;
    BinaryText::EncodeOptions options;
    bool selectionOnly = false;
};

// File > Export as Intel HEX / S-Record / Base64...: the format, the address of the
// first byte, the record length and S-Records' address size; the window asks for the file.
class BinaryTextDialog : public QDialog
{
    Q_OBJECT

public:
    // `selection`: bytes selected in the hex view (0: none), `selectionStart` their offset.
    BinaryTextDialog(qint64 size, qint64 selection, qint64 selectionStart, QWidget *parent = nullptr);

    BinaryTextExport choice() const;
    static QString suffix(BinaryText::Kind kind); // "hex", "s19", "b64"

private:
    void update();

    QComboBox *m_kind;
    QLineEdit *m_address;
    QSpinBox *m_perRecord;
    QComboBox *m_addressBytes;
    QLineEdit *m_start;
    QCheckBox *m_selectionOnly;
    QLabel *m_error;
    QDialogButtonBox *m_buttons;
    qint64 m_selectionStart;
};

} // namespace wplus

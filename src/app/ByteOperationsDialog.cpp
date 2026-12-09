#include "ByteOperationsDialog.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSpinBox>
#include <QVBoxLayout>

namespace wplus {

namespace {

constexpr int kInsert = -1; // the combo's value for "Insert Bytes"

} // namespace

ByteOperationsDialog::ByteOperationsDialog(qint64 selected, bool wholeFile, QWidget *parent)
    : QDialog(parent)
    , m_op(new QComboBox(this))
    , m_operand(new QLineEdit(this))
    , m_pattern(new QLineEdit(this))
    , m_count(new QSpinBox(this))
    , m_unit(new QComboBox(this))
    , m_order(new QComboBox(this))
    , m_signed(new QCheckBox(tr("&Signed (division, modulo, shifting right)"), this))
    , m_scope(new QLabel(this))
    , m_error(new QLabel(this))
    , m_buttons(new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this))
    , m_selected(selected)
    , m_wholeFile(wholeFile)
{
    setWindowTitle(tr("Byte Operations"));
    setObjectName(QStringLiteral("byteOperationsDialog"));
    using Op = ByteOps::Op;
    const std::pair<int, QString> ops[] = {
        {int(Op::Xor), tr("XOR")},
        {int(Op::And), tr("AND")},
        {int(Op::Or), tr("OR")},
        {int(Op::Not), tr("NOT (invert bits)")},
        {int(Op::Add), tr("Add")},
        {int(Op::Subtract), tr("Subtract")},
        {int(Op::Multiply), tr("Multiply")},
        {int(Op::Divide), tr("Divide")},
        {int(Op::Modulo), tr("Modulo")},
        {int(Op::Negate), tr("Negate")},
        {int(Op::Set), tr("Set to a value")},
        {int(Op::ShiftLeft), tr("Shift left (bits)")},
        {int(Op::ShiftRight), tr("Shift right (bits)")},
        {int(Op::RotateLeft), tr("Rotate left (bits)")},
        {int(Op::RotateRight), tr("Rotate right (bits)")},
        {int(Op::SwapOrder), tr("Swap byte order of each unit")},
        {int(Op::Reverse), tr("Reverse all bytes")},
        {int(Op::Fill), tr("Fill with a pattern")},
        {kInsert, tr("Insert bytes at the caret")},
    };
    m_op->setObjectName(QStringLiteral("byteOperation"));
    for (const auto &[value, text] : ops)
        m_op->addItem(text, value);
    m_operand->setObjectName(QStringLiteral("byteOperand"));
    m_operand->setPlaceholderText(tr("decimal, 0x hex, 0b binary, negative"));
    m_pattern->setObjectName(QStringLiteral("bytePattern"));
    m_pattern->setPlaceholderText(tr("hex bytes, e.g. 00 or DE AD BE EF"));
    m_count->setObjectName(QStringLiteral("byteCount"));
    m_count->setRange(1, 64 * 1024 * 1024);
    m_count->setValue(16);
    m_count->setSuffix(tr(" bytes"));
    m_unit->setObjectName(QStringLiteral("byteUnit"));
    for (const int unit : {1, 2, 4, 8})
        m_unit->addItem(tr("%n byte(s)", nullptr, unit), unit);
    m_order->setObjectName(QStringLiteral("byteOrder"));
    m_order->addItem(tr("Little endian (Intel)"), false);
    m_order->addItem(tr("Big endian (Motorola, network)"), true);
    m_error->setObjectName(QStringLiteral("byteOperationError"));
    m_error->setStyleSheet(QStringLiteral("color: #c62828"));
    m_error->setWordWrap(true);

    auto *form = new QFormLayout;
    form->addRow(tr("&Operation:"), m_op);
    form->addRow(tr("&Value:"), m_operand);
    form->addRow(tr("&Pattern:"), m_pattern);
    form->addRow(tr("&Count:"), m_count);
    form->addRow(tr("&Unit:"), m_unit);
    form->addRow(tr("Byte o&rder:"), m_order);
    form->addRow(m_signed);
    auto *layout = new QVBoxLayout(this);
    layout->addWidget(m_scope);
    layout->addLayout(form);
    layout->addWidget(m_error);
    layout->addWidget(m_buttons);
    connect(m_buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(m_buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    for (QComboBox *combo : {m_op, m_unit})
        connect(combo, &QComboBox::currentIndexChanged, this, &ByteOperationsDialog::update);
    connect(m_operand, &QLineEdit::textChanged, this, &ByteOperationsDialog::update);
    connect(m_pattern, &QLineEdit::textChanged, this, &ByteOperationsDialog::update);
    update();
}

bool ByteOperationsDialog::inserts() const
{
    return m_op->currentData().toInt() == kInsert;
}

ByteOps::Options ByteOperationsDialog::options() const
{
    ByteOps::Options options;
    options.op = ByteOps::Op(std::max(0, m_op->currentData().toInt()));
    options.unit = m_unit->currentData().toInt();
    options.bigEndian = m_order->currentData().toBool();
    options.isSigned = m_signed->isChecked();
    options.operand = ByteOps::parseOperand(m_operand->text(), options.unit).value_or(0);
    options.pattern = ByteOps::parseHexPattern(m_pattern->text()).value_or(QByteArray());
    return options;
}

QByteArray ByteOperationsDialog::insertBytes() const
{
    const QByteArray pattern = ByteOps::parseHexPattern(m_pattern->text()).value_or(QByteArray(1, '\0'));
    QByteArray bytes(m_count->value(), Qt::Uninitialized);
    for (qsizetype i = 0; i < bytes.size(); ++i)
        bytes[i] = pattern[i % pattern.size()];
    return bytes;
}

void ByteOperationsDialog::update()
{
    const int value = m_op->currentData().toInt();
    const bool insert = value == kInsert;
    const ByteOps::Op op = ByteOps::Op(std::max(0, value));
    const bool fill = !insert && op == ByteOps::Op::Fill;
    const bool operand = !insert && ByteOps::needsOperand(op);
    const bool units = !insert && !fill && op != ByteOps::Op::Reverse;
    m_operand->setEnabled(operand);
    m_pattern->setEnabled(fill || insert);
    m_count->setEnabled(insert);
    m_unit->setEnabled(units);
    m_order->setEnabled(units && m_unit->currentData().toInt() > 1);
    m_signed->setEnabled(op == ByteOps::Op::Divide || op == ByteOps::Op::Modulo || op == ByteOps::Op::ShiftRight);
    m_scope->setText(insert ? tr("Inserts bytes at the caret.")
                     : m_wholeFile ? tr("Works on the whole file (%L1 bytes).").arg(m_selected)
                                   : tr("Works on the %L1 selected bytes.").arg(m_selected));
    QString error;
    if (operand && !ByteOps::parseOperand(m_operand->text(), m_unit->currentData().toInt()))
        error = m_operand->text().trimmed().isEmpty() ? tr("Type a value.") : tr("The value does not fit the unit.");
    if ((fill || (insert && !m_pattern->text().trimmed().isEmpty())) && !ByteOps::parseHexPattern(m_pattern->text()))
        error = tr("The pattern must be hex bytes.");
    if (!insert && m_selected == 0)
        error = tr("There are no bytes to work on.");
    m_error->setText(error);
    m_error->setVisible(!error.isEmpty());
    m_buttons->button(QDialogButtonBox::Ok)->setEnabled(error.isEmpty());
}

} // namespace wplus

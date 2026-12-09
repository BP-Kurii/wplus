#include "BinaryTextDialog.h"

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

// "0x1000", "1000h", "4096"; empty: nullopt with ok.
std::optional<quint64> parseAddress(QString text, bool *ok)
{
    text = text.trimmed();
    *ok = true;
    if (text.isEmpty())
        return std::nullopt;
    int base = 10;
    if (text.startsWith(QLatin1String("0x"), Qt::CaseInsensitive)) {
        text = text.mid(2);
        base = 16;
    } else if (text.endsWith(QLatin1Char('h'), Qt::CaseInsensitive)) {
        text.chop(1);
        base = 16;
    }
    const quint64 value = text.toULongLong(ok, base);
    return *ok ? std::optional(value) : std::nullopt;
}

} // namespace

BinaryTextDialog::BinaryTextDialog(qint64 size, qint64 selection, qint64 selectionStart, QWidget *parent)
    : QDialog(parent)
    , m_kind(new QComboBox(this))
    , m_address(new QLineEdit(QStringLiteral("0x0"), this))
    , m_perRecord(new QSpinBox(this))
    , m_addressBytes(new QComboBox(this))
    , m_start(new QLineEdit(this))
    , m_selectionOnly(new QCheckBox(tr("Only the &selected %L1 bytes").arg(selection), this))
    , m_error(new QLabel(this))
    , m_buttons(new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this))
    , m_selectionStart(selectionStart)
{
    setWindowTitle(tr("Export as Intel HEX / S-Record / Base64"));
    setObjectName(QStringLiteral("binaryTextDialog"));
    m_kind->setObjectName(QStringLiteral("binaryTextKind"));
    for (const auto kind : {BinaryText::Kind::IntelHex, BinaryText::Kind::SRecord, BinaryText::Kind::Base64})
        m_kind->addItem(BinaryText::name(kind), int(kind));
    m_address->setObjectName(QStringLiteral("binaryTextAddress"));
    m_address->setToolTip(tr("The address of the first byte, e.g. 0x08000000 for a microcontroller's flash"));
    m_perRecord->setObjectName(QStringLiteral("binaryTextPerRecord"));
    m_perRecord->setRange(1, 250);
    m_perRecord->setValue(16);
    m_perRecord->setSuffix(tr(" bytes"));
    m_addressBytes->setObjectName(QStringLiteral("binaryTextAddressBytes"));
    m_addressBytes->addItem(tr("Automatic"), 0);
    m_addressBytes->addItem(tr("16 bits (S1/S9)"), 2);
    m_addressBytes->addItem(tr("24 bits (S2/S8)"), 3);
    m_addressBytes->addItem(tr("32 bits (S3/S7)"), 4);
    m_start->setObjectName(QStringLiteral("binaryTextStart"));
    m_start->setPlaceholderText(tr("none"));
    m_start->setToolTip(tr("Where the program starts; written as a start record"));
    m_selectionOnly->setObjectName(QStringLiteral("binaryTextSelection"));
    m_selectionOnly->setEnabled(selection > 0);
    m_selectionOnly->setChecked(selection > 0);
    // The selection keeps its address in the file unless the user types another one.
    const auto addressFor = [this](bool selected) {
        m_address->setText(QStringLiteral("0x%1").arg(QString::number(selected ? m_selectionStart : 0, 16).toUpper()));
    };
    addressFor(selection > 0);
    connect(m_selectionOnly, &QCheckBox::toggled, this, addressFor);
    m_error->setStyleSheet(QStringLiteral("color: #c62828"));
    m_error->setWordWrap(true);

    auto *form = new QFormLayout;
    form->addRow(tr("&Format:"), m_kind);
    form->addRow(tr("&Address of the first byte:"), m_address);
    form->addRow(tr("Bytes per &record:"), m_perRecord);
    form->addRow(tr("Address &size:"), m_addressBytes);
    form->addRow(tr("S&tart address:"), m_start);
    auto *layout = new QVBoxLayout(this);
    layout->addWidget(new QLabel(tr("%L1 bytes in the document.").arg(size), this));
    layout->addLayout(form);
    layout->addWidget(m_selectionOnly);
    layout->addWidget(m_error);
    layout->addWidget(m_buttons);
    connect(m_buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(m_buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(m_kind, &QComboBox::currentIndexChanged, this, &BinaryTextDialog::update);
    connect(m_address, &QLineEdit::textChanged, this, &BinaryTextDialog::update);
    connect(m_start, &QLineEdit::textChanged, this, &BinaryTextDialog::update);
    update();
}

BinaryTextExport BinaryTextDialog::choice() const
{
    BinaryTextExport choice;
    choice.kind = BinaryText::Kind(m_kind->currentData().toInt());
    bool ok = false;
    choice.options.address = parseAddress(m_address->text(), &ok).value_or(0);
    choice.options.start = parseAddress(m_start->text(), &ok);
    choice.options.bytesPerRecord = m_perRecord->value();
    choice.options.addressBytes = m_addressBytes->currentData().toInt();
    choice.selectionOnly = m_selectionOnly->isChecked();
    return choice;
}

QString BinaryTextDialog::suffix(BinaryText::Kind kind)
{
    switch (kind) {
    case BinaryText::Kind::IntelHex:
        return QStringLiteral("hex");
    case BinaryText::Kind::SRecord:
        return QStringLiteral("s19");
    case BinaryText::Kind::Base64:
        return QStringLiteral("b64");
    }
    return {};
}

void BinaryTextDialog::update()
{
    const auto kind = BinaryText::Kind(m_kind->currentData().toInt());
    const bool records = kind != BinaryText::Kind::Base64;
    m_address->setEnabled(records);
    m_perRecord->setEnabled(records);
    m_perRecord->setMaximum(kind == BinaryText::Kind::IntelHex ? 255 : 250);
    m_start->setEnabled(records);
    m_addressBytes->setEnabled(kind == BinaryText::Kind::SRecord);
    bool addressOk = false;
    bool startOk = false;
    parseAddress(m_address->text(), &addressOk);
    parseAddress(m_start->text(), &startOk);
    const QString error = !records || (addressOk && startOk) ? QString() : tr("An address is decimal, 0x hex or ends in h.");
    m_error->setText(error);
    m_error->setVisible(!error.isEmpty());
    m_buttons->button(QDialogButtonBox::Ok)->setEnabled(error.isEmpty());
}

} // namespace wplus

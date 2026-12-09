#include "GoToDialog.h"

#include "core/ByteInspector.h"

#include <QDialogButtonBox>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QPushButton>
#include <QRadioButton>
#include <QVBoxLayout>

namespace wplus {

namespace {

QString number(qint64 value)
{
    return value < 0 ? QStringLiteral("…") : QLocale().toString(value);
}

QString hex(quint64 value)
{
    return QStringLiteral("0x") + QString::number(value, 16).toUpper();
}

} // namespace

GoToDialog::GoToDialog(QWidget *parent)
    : QDialog(parent)
    , m_line(new QRadioButton(tr("&Line"), this))
    , m_character(new QRadioButton(tr("&Character position"), this))
    , m_offset(new QRadioButton(tr("&Offset (byte)"), this))
    , m_address(new QRadioButton(tr("&Address"), this))
    , m_rva(new QRadioButton(tr("&RVA"), this))
    , m_value(new QLineEdit(this))
    , m_range(new QLabel(this))
    , m_totals(new QLabel(this))
    , m_caret(new QLabel(this))
{
    setWindowTitle(tr("Go To"));
    m_line->setObjectName(QStringLiteral("goToLine"));
    m_character->setObjectName(QStringLiteral("goToCharacter"));
    m_offset->setObjectName(QStringLiteral("goToOffset"));
    m_address->setObjectName(QStringLiteral("goToAddress"));
    m_rva->setObjectName(QStringLiteral("goToRva"));
    m_value->setObjectName(QStringLiteral("goToValue"));
    m_range->setObjectName(QStringLiteral("goToRange"));
    m_totals->setObjectName(QStringLiteral("goToTotals"));
    m_caret->setObjectName(QStringLiteral("goToCaret"));
    m_address->setToolTip(tr("Virtual address in the loaded program (hexadecimal)"));
    m_rva->setToolTip(tr("Relative virtual address: the address minus the image base (hexadecimal)"));
    m_address->hide();
    m_rva->hide();
    m_caret->hide();
    m_caret->setTextInteractionFlags(Qt::TextSelectableByMouse);

    auto *targets = new QGroupBox(tr("Go to"), this);
    auto *targetLayout = new QHBoxLayout(targets);
    for (QRadioButton *button : {m_line, m_character, m_offset, m_address, m_rva}) {
        targetLayout->addWidget(button);
        connect(button, &QRadioButton::toggled, this, [this](bool on) {
            if (!on)
                return;
            // Show where the caret is now, in the new unit.
            QString text;
            switch (target()) {
            case Target::Line:
                text = m_current.line < 0 ? QString() : QString::number(m_current.line);
                break;
            case Target::Character:
                text = m_current.character < 0 ? QString() : QString::number(m_current.character);
                break;
            case Target::Offset:
                text = hex(quint64(m_current.offset));
                break;
            case Target::Address:
            case Target::Rva:
                if (m_map) {
                    if (const auto at = m_map->addressOf(m_current.offset).address)
                        text = hex(target() == Target::Rva ? *at - m_map->imageBase : *at);
                }
                break;
            }
            m_value->setText(text);
            m_value->selectAll();
            update();
        });
    }
    connect(m_value, &QLineEdit::textChanged, this, &GoToDialog::update);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    m_go = buttons->button(QDialogButtonBox::Ok);
    m_go->setText(tr("&Go"));
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);

    auto *form = new QFormLayout;
    form->addRow(tr("&Value:"), m_value);
    form->addRow(QString(), m_range);
    auto *layout = new QVBoxLayout(this);
    layout->addWidget(targets);
    layout->addLayout(form);
    layout->addWidget(m_totals);
    layout->addWidget(m_caret);
    layout->addWidget(buttons);
    m_line->setChecked(true);
}

void GoToDialog::setup(Target target, const Totals &totals, const Position &current)
{
    m_totalsValue = totals;
    m_current = current;
    // Toggle once, so the value is filled in for the target even if it was checked already.
    m_line->setChecked(true);
    m_offset->setChecked(true);
    setTarget(target);
    update();
}

void GoToDialog::setCharacters(qint64 total, qint64 current)
{
    m_totalsValue.characters = total;
    m_current.character = current;
    if (target() == Target::Character && m_value->text().isEmpty() && current >= 0) {
        m_value->setText(QString::number(current));
        m_value->selectAll();
    }
    update();
}

void GoToDialog::setExecutable(const std::optional<ExecutableMap> &map)
{
    m_map = map;
    m_address->setVisible(m_map.has_value());
    m_rva->setVisible(m_map && m_map->kind == ExecutableMap::Kind::Pe);
    m_caret->setVisible(m_map.has_value());
    if (!m_address->isVisible() && m_address->isChecked())
        m_offset->setChecked(true);
    if (!m_rva->isVisible() && m_rva->isChecked())
        m_offset->setChecked(true);
}

QRadioButton *GoToDialog::button(Target target) const
{
    switch (target) {
    case Target::Line:
        return m_line;
    case Target::Character:
        return m_character;
    case Target::Offset:
        return m_offset;
    case Target::Address:
        return m_address;
    case Target::Rva:
        return m_rva;
    }
    return m_line;
}

GoToDialog::Target GoToDialog::target() const
{
    for (Target t : {Target::Character, Target::Offset, Target::Address, Target::Rva})
        if (button(t)->isChecked())
            return t;
    return Target::Line;
}

void GoToDialog::setTarget(Target target)
{
    QRadioButton *wanted = button(target);
    // Addresses only in program files.
    (wanted->isHidden() && (target == Target::Address || target == Target::Rva) ? m_offset : wanted)->setChecked(true);
}

void GoToDialog::setText(const QString &text)
{
    m_value->setText(text);
}

std::optional<qint64> GoToDialog::value() const
{
    const QString text = m_value->text().trimmed();
    switch (target()) {
    case Target::Line: {
        bool ok = false;
        const qint64 line = QLocale().toLongLong(text, &ok);
        const qint64 plain = ok ? line : text.toLongLong(&ok);
        if (!ok || plain < 1 || (m_totalsValue.lines >= 0 && plain > m_totalsValue.lines))
            return std::nullopt;
        return plain;
    }
    case Target::Character: {
        bool ok = false;
        qint64 character = QLocale().toLongLong(text, &ok);
        if (!ok)
            character = text.toLongLong(&ok);
        if (!ok || character < 0 || m_totalsValue.characters < 0 || character > m_totalsValue.characters)
            return std::nullopt;
        return character;
    }
    case Target::Offset: {
        const auto offset = parseOffset(text, m_current.offset);
        if (!offset || *offset < 0 || *offset > m_totalsValue.bytes)
            return std::nullopt;
        return offset;
    }
    case Target::Address:
    case Target::Rva: {
        const auto typed = parseAddress(text);
        if (!m_map || !typed)
            return std::nullopt;
        const auto offset = m_map->locate(target() == Target::Rva ? m_map->imageBase + *typed : *typed).fileOffset;
        if (!offset || *offset < 0 || *offset > m_totalsValue.bytes)
            return std::nullopt;
        return offset;
    }
    }
    return std::nullopt;
}

QString GoToDialog::caretText() const
{
    QString where;
    const auto at = m_map->addressOf(m_current.offset);
    if (!at.address)
        where = tr("Caret: offset %1, not loaded into memory").arg(hex(quint64(m_current.offset)));
    else if (m_map->kind == ExecutableMap::Kind::Pe)
        where = tr("Caret: address %1, RVA %2 (%3)").arg(hex(*at.address), hex(*at.address - m_map->imageBase), at.region);
    else
        where = tr("Caret: address %1 (%2)").arg(hex(*at.address), at.region);
    return tr("%1, image base %2. %3").arg(m_map->format, hex(m_map->imageBase), where);
}

void GoToDialog::update()
{
    switch (target()) {
    case Target::Line:
        m_range->setText(m_totalsValue.lines < 0 ? tr("The file is still being indexed; lines further on follow.")
                                                 : tr("1 to %1").arg(number(m_totalsValue.lines)));
        break;
    case Target::Character:
        m_range->setText(m_totalsValue.characters < 0 ? tr("Counting the characters…")
                                                      : tr("0 (start) to %1 (end)").arg(number(m_totalsValue.characters)));
        break;
    case Target::Offset:
        m_range->setText(tr("0 to %1; 0x1F or 1Fh is hexadecimal, +/- relative to the caret").arg(number(m_totalsValue.bytes)));
        break;
    case Target::Address:
    case Target::Rva: {
        const auto typed = parseAddress(m_value->text());
        if (!m_map || !typed) {
            m_range->setText(tr("Hexadecimal; #123 is decimal"));
            break;
        }
        const quint64 address = target() == Target::Rva ? m_map->imageBase + *typed : *typed;
        const ExecutableMap::Place place = m_map->locate(address);
        if (place.region.isEmpty())
            m_range->setText(tr("%1 is outside every section").arg(hex(address)));
        else if (!place.fileOffset || *place.fileOffset > m_totalsValue.bytes)
            m_range->setText(tr("%1 in %2 has no bytes in the file (filled with zeros when loaded)").arg(hex(address), place.region));
        else
            m_range->setText(tr("Address %1 in %2: file offset %3").arg(hex(address), place.region, hex(quint64(*place.fileOffset))));
        break;
    }
    }
    m_totals->setText(tr("%1 lines, %2 characters, %3 bytes")
                          .arg(number(m_totalsValue.lines), number(m_totalsValue.characters), number(m_totalsValue.bytes)));
    if (m_map)
        m_caret->setText(caretText());
    m_go->setEnabled(value().has_value());
}

} // namespace wplus

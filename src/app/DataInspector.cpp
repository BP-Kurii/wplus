#include "DataInspector.h"

#include "BinaryStructureModel.h"

#include <QComboBox>
#include <QFontDatabase>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QRegularExpression>
#include <QSplitter>
#include <QTreeView>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <algorithm>
#include <climits>

namespace wplus {

namespace {

// Rows of the table that are a format's details, not an inspector type.
constexpr int kDetailRow = -1;
// The byte order box: automatic (from the format), little, big.
constexpr int kAutomatic = -1;

} // namespace

DataInspector::DataInspector(QWidget *parent)
    : QWidget(parent)
    , m_order(new QComboBox(this))
    , m_values(new QTreeWidget(this))
    , m_offset(new QLabel(this))
    , m_path(new QTreeView(this))
    , m_structure(new BinaryStructureModel(this))
    , m_fieldValue(new QLineEdit(this))
    , m_note(new QLabel(this))
{
    m_order->setObjectName(QStringLiteral("byteOrder"));
    m_order->addItem(QString(), kAutomatic); // text set in refresh(): which order it uses
    m_order->addItem(tr("Little endian (Intel)"), int(ByteOrder::Little));
    m_order->addItem(tr("Big endian (Motorola, network)"), int(ByteOrder::Big));
    m_order->setToolTip(tr("Automatic uses the byte order of the file format (or of the field at the caret)"));
    connect(m_order, &QComboBox::currentIndexChanged, this, &DataInspector::refresh);
    m_values->setObjectName(QStringLiteral("inspectorValues"));
    m_values->setColumnCount(2);
    m_values->setHeaderLabels({tr("Type"), tr("Value")});
    m_values->setRootIsDecorated(false);
    m_values->setUniformRowHeights(true);
    m_values->header()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    m_values->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    m_values->setSelectionMode(QAbstractItemView::SingleSelection);
    m_values->setEditTriggers(QAbstractItemView::DoubleClicked | QAbstractItemView::EditKeyPressed);
    connect(m_values, &QTreeWidget::itemChanged, this, &DataInspector::itemEdited);
    // Below the values: the file's whole structure, the part at the caret selected; a click
    // (or Enter) on a part moves the caret there. Then the field's value.
    m_path->setObjectName(QStringLiteral("inspectorPath"));
    m_path->setModel(m_structure);
    m_path->setHeaderHidden(true);
    m_path->setUniformRowHeights(true);
    m_path->setSelectionMode(QAbstractItemView::SingleSelection);
    m_path->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_path->setExpandsOnDoubleClick(true);
    m_path->hide();
    const auto activate = [this](const QModelIndex &index) {
        if (m_selecting)
            return;
        if (const BinaryRegion *region = m_structure->regionAt(index)) {
            m_currentRegion = m_structure->regionOf(index);
            emit regionActivated(region->start, region->end);
        }
    };
    connect(m_path, &QTreeView::clicked, this, activate);
    connect(m_path, &QTreeView::activated, this, activate);
    m_fieldValue->setObjectName(QStringLiteral("inspectorFieldValue"));
    m_fieldValue->setToolTip(tr("The field's value; Enter writes a changed value into the file"));
    m_fieldValue->hide();
    connect(m_fieldValue, &QLineEdit::returnPressed, this, [this] {
        if (!m_fieldValue->isReadOnly() && !editField(m_fieldValue->text()))
            setNote(tr("\"%1\" is no valid %2 value.").arg(m_fieldValue->text(), m_field ? m_field->type : QString()));
    });
    m_note->setWordWrap(true);
    m_note->hide();
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(4, 4, 4, 4);
    layout->addWidget(m_order);
    layout->addWidget(m_offset);
    // Values and structure share the height; the user moves the border between them.
    auto *split = new QSplitter(Qt::Vertical, this);
    split->setObjectName(QStringLiteral("inspectorSplit"));
    split->setChildrenCollapsible(false);
    split->addWidget(m_values);
    split->addWidget(m_path);
    split->setStretchFactor(0, 1);
    split->setStretchFactor(1, 1);
    layout->addWidget(split, 1);
    layout->addWidget(m_fieldValue);
    layout->addWidget(m_note);
}

ByteOrder DataInspector::byteOrder() const
{
    const int chosen = m_order->currentData().toInt();
    if (chosen == kAutomatic)
        return m_formatOrder.value_or(ByteOrder::Little);
    return ByteOrder(chosen);
}

void DataInspector::setChosenByteOrder(int choice)
{
    m_order->setCurrentIndex(std::clamp(choice, 0, m_order->count() - 1));
}

void DataInspector::setFormatByteOrder(std::optional<ByteOrder> order)
{
    if (m_formatOrder == order)
        return;
    m_formatOrder = order;
    refresh();
}

void DataInspector::showBytes(const QByteArray &bytes, qint64 offset, qint64 selected)
{
    m_bytes = bytes;
    m_offsetValue = offset;
    m_selected = selected;
    refresh();
}

void DataInspector::setField(const std::optional<Field> &field)
{
    m_field = field;
    m_fieldValue->setVisible(field.has_value());
    if (field) {
        if (!m_fieldValue->hasFocus() || m_fieldValue->isReadOnly())
            m_fieldValue->setText(field->value);
        // Numbers of a fixed size can be changed in place; text only when the format adjusts the
        // sizes around it.
        m_fieldValue->setReadOnly((!numberType(field->type, field->size).has_value() && !field->textEditable) || !m_editable);
    }
    refresh(); // the format's rows in the table
}

void DataInspector::setStructure(std::shared_ptr<const BinaryStructure> structure, int current)
{
    const bool reset = structure != m_structure->structure();
    m_structure->setStructure(std::move(structure));
    m_path->setVisible(m_structure->rowCount() > 0);
    if (!reset && current == m_currentRegion)
        return; // nothing new: the user's scrolling and opened sections stay
    m_currentRegion = current;
    m_selecting = true;
    const QModelIndex index = m_structure->indexOf(current);
    if (index.isValid()) {
        for (QModelIndex parent = index.parent(); parent.isValid(); parent = parent.parent())
            m_path->expand(parent);
        m_path->setCurrentIndex(index);
        m_path->scrollTo(index);
    } else {
        m_path->clearSelection();
    }
    m_selecting = false;
}

void DataInspector::setNote(const QString &note)
{
    m_note->setText(note);
    m_note->setVisible(!note.isEmpty());
}

void DataInspector::setEditable(bool editable)
{
    if (m_editable == editable)
        return;
    m_editable = editable;
    setField(m_field);
}

QString DataInspector::value(InspectorType type) const
{
    for (int i = 0; i < m_values->topLevelItemCount(); ++i) {
        const QTreeWidgetItem *item = m_values->topLevelItem(i);
        if (item->data(0, Qt::UserRole).toInt() == int(type))
            return item->text(1);
    }
    return {};
}

QString DataInspector::detail(const QString &label) const
{
    for (int i = 0; i < m_values->topLevelItemCount(); ++i) {
        const QTreeWidgetItem *item = m_values->topLevelItem(i);
        if (item->data(0, Qt::UserRole).toInt() == kDetailRow && item->text(0) == label)
            return item->text(1);
    }
    return {};
}

bool DataInspector::isEmphasized(InspectorType type) const
{
    for (int i = 0; i < m_values->topLevelItemCount(); ++i) {
        const QTreeWidgetItem *item = m_values->topLevelItem(i);
        if (item->data(0, Qt::UserRole).toInt() == int(type))
            return item->font(0).bold();
    }
    return false;
}

bool DataInspector::editValue(InspectorType type, const QString &text)
{
    if (m_offsetValue < 0 || !m_editable)
        return false;
    const std::optional<QByteArray> bytes = encodeValue(type, text, byteOrder());
    if (!bytes)
        return false;
    emit writeRequested(m_offsetValue, *bytes);
    return true;
}

bool DataInspector::editField(const QString &text)
{
    if (!m_field || !m_editable)
        return false;
    const auto number = numberType(m_field->type, m_field->size);
    if (!number && m_field->textEditable) {
        if (text == m_field->value)
            return true; // nothing changed
        emit textEditRequested(m_field->start, m_field->start + m_field->size, text);
        return true;
    }
    if (!number)
        return false;
    const std::optional<QByteArray> bytes = encodeValue(number->first, text, number->second);
    if (!bytes)
        return false;
    emit writeRequested(m_field->start, *bytes);
    return true;
}

std::optional<std::pair<InspectorType, ByteOrder>> DataInspector::numberType(const QString &type, qint64 size)
{
    // "Int32 LE", "UInt8", "Float64 BE" (as binary formats name their fields).
    static const QRegularExpression pattern(QStringLiteral("^(U?Int|Float)(8|16|32|64)(?: (LE|BE))?$"));
    const QRegularExpressionMatch match = pattern.match(type);
    if (!match.hasMatch())
        return std::nullopt;
    const QString kind = match.captured(1);
    const int bits = match.captured(2).toInt();
    if (size != bits / 8)
        return std::nullopt;
    const ByteOrder order = match.captured(3) == QLatin1String("BE") ? ByteOrder::Big : ByteOrder::Little;
    if (kind == QLatin1String("Float")) {
        if (bits == 32)
            return std::make_pair(InspectorType::Float32, order);
        if (bits == 64)
            return std::make_pair(InspectorType::Float64, order);
        return std::nullopt;
    }
    const bool isSigned = kind == QLatin1String("Int");
    switch (bits) {
    case 8: return std::make_pair(isSigned ? InspectorType::Int8 : InspectorType::UInt8, order);
    case 16: return std::make_pair(isSigned ? InspectorType::Int16 : InspectorType::UInt16, order);
    case 32: return std::make_pair(isSigned ? InspectorType::Int32 : InspectorType::UInt32, order);
    default: return std::make_pair(isSigned ? InspectorType::Int64 : InspectorType::UInt64, order);
    }
}

void DataInspector::itemEdited(QTreeWidgetItem *item, int column)
{
    if (m_refreshing || column != 1)
        return;
    const int kind = item->data(0, Qt::UserRole).toInt();
    if (kind == kDetailRow)
        return;
    const InspectorType type = InspectorType(kind);
    const QString text = item->text(1);
    if (!editValue(type, text)) {
        setNote(tr("\"%1\" is no valid %2 value.").arg(text, typeName(type)));
        refresh(); // back to the bytes' value
    }
}

void DataInspector::refresh()
{
    m_refreshing = true;
    // "Automatic" says which order it uses.
    const ByteOrder automatic = m_formatOrder.value_or(ByteOrder::Little);
    m_order->setItemText(0, automatic == ByteOrder::Big ? tr("Automatic: big endian (file format)")
                                                        : m_formatOrder ? tr("Automatic: little endian (file format)")
                                                                        : tr("Automatic: little endian"));
    QString offset;
    if (m_offsetValue >= 0) {
        offset = tr("Offset: 0x%1 (%2)").arg(QString::number(m_offsetValue, 16).toUpper()).arg(m_offsetValue);
        if (m_selected > 0)
            offset += QLatin1String(", ") + tr("%n byte(s) selected", nullptr, int(std::min<qint64>(m_selected, INT_MAX)));
    }
    m_offset->setText(offset);
    // The format's rows first, then the inspector's types.
    const std::vector<std::pair<QString, QString>> details = m_field ? m_field->details : std::vector<std::pair<QString, QString>>{};
    const std::vector<InspectedValue> values = inspectBytes(m_bytes, byteOrder());
    const int rows = int(details.size() + values.size());
    if (m_values->topLevelItemCount() != rows) {
        m_values->clear();
        for (int i = 0; i < rows; ++i)
            new QTreeWidgetItem(m_values, {QString(), QString()});
    }
    const QBrush tint = palette().alternateBase();
    for (size_t i = 0; i < details.size(); ++i) {
        QTreeWidgetItem *item = m_values->topLevelItem(int(i));
        item->setData(0, Qt::UserRole, kDetailRow);
        item->setText(0, details[i].first);
        item->setText(1, details[i].second);
        item->setToolTip(0, tr("From the file format"));
        item->setToolTip(1, details[i].second);
        item->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable);
        for (int column = 0; column < 2; ++column) {
            item->setBackground(column, tint);
            QFont font = item->font(column);
            font.setBold(false);
            item->setFont(column, font);
        }
    }
    for (size_t i = 0; i < values.size(); ++i) {
        QTreeWidgetItem *item = m_values->topLevelItem(int(details.size() + i));
        item->setData(0, Qt::UserRole, int(values[i].type));
        item->setText(0, typeName(values[i].type));
        item->setText(1, values[i].value.value_or(QString()));
        const bool number = numberSize(values[i].type) > 0;
        item->setToolTip(0, QString());
        item->setToolTip(1, number && m_editable ? tr("%n byte(s); double click to change", nullptr, values[i].size)
                                                 : tr("%n byte(s)", nullptr, values[i].size));
        Qt::ItemFlags flags = Qt::ItemIsEnabled | Qt::ItemIsSelectable;
        if (number && m_editable && values[i].value)
            flags |= Qt::ItemIsEditable;
        item->setFlags(flags);
        // The types the selection is exactly as large as.
        const bool emphasized = m_selected > 0 && values[i].size == m_selected;
        for (int column = 0; column < 2; ++column) {
            item->setBackground(column, QBrush());
            QFont font = item->font(column);
            font.setBold(emphasized);
            item->setFont(column, font);
        }
    }
    m_refreshing = false;
}

QString DataInspector::typeName(InspectorType type)
{
    switch (type) {
    case InspectorType::Int8: return tr("Int8");
    case InspectorType::UInt8: return tr("UInt8");
    case InspectorType::Int16: return tr("Int16");
    case InspectorType::UInt16: return tr("UInt16");
    case InspectorType::Int32: return tr("Int32");
    case InspectorType::UInt32: return tr("UInt32");
    case InspectorType::Int64: return tr("Int64");
    case InspectorType::UInt64: return tr("UInt64");
    case InspectorType::Float32: return tr("Float (32 bit)");
    case InspectorType::Float64: return tr("Double (64 bit)");
    case InspectorType::Binary: return tr("Binary");
    case InspectorType::Ascii: return tr("ASCII");
    case InspectorType::Utf8: return tr("UTF-8");
    case InspectorType::Utf16: return tr("UTF-16");
    case InspectorType::UnixTime32: return tr("Unix time (32 bit)");
    case InspectorType::UnixTime64: return tr("Unix time (64 bit)");
    case InspectorType::FileTime: return tr("Windows FILETIME");
    case InspectorType::DosDateTime: return tr("DOS date and time");
    case InspectorType::Guid: return tr("GUID");
    }
    return {};
}

} // namespace wplus

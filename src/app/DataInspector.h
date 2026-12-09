#pragma once

#include "core/ByteInspector.h"

#include <QWidget>

#include <memory>
#include <optional>
#include <utility>

class QComboBox;
class QLabel;
class QLineEdit;
class QTreeView;
class QTreeWidget;
class QTreeWidgetItem;

namespace wplus {

struct BinaryStructure;
class BinaryStructureModel;

// The data inspector of the hex view: the bytes at the caret (or at the start of
// the selection) as integers, floating point numbers, characters, dates and a GUID, in the
// chosen byte order. A binary format adds rows of its own at the top of the table (the
// innermost part's BinaryRegion::details, e.g. a GVAS property's type, name and value), and
// below the table the file's whole structure as a tree: the part at the caret is selected
// (its sections opened), a click on a part moves the caret there (regionActivated). Numbers
// can be edited: a double click on
// a value, or the field's value; the window writes the bytes (writeRequested). Text fields too,
// when the format can give them another length (textEditRequested).
class DataInspector : public QWidget
{
    Q_OBJECT

public:
    // The field of the file's structure at the inspected offset.
    struct Field
    {
        QString name;  // the field's name
        QString type;  // e.g. "Int32 LE", "Float32 LE", "FString"
        QString value; // as the format shows it
        qint64 start = -1;
        qint64 size = 0;
        std::vector<std::pair<QString, QString>> details; // the format's rows for the table
        bool textEditable = false; // text the format can write with another length
    };

    explicit DataInspector(QWidget *parent = nullptr);

    // The bytes from the offset on (16 are enough), the offset, and how many bytes are
    // selected (0: none); rows of that size are emphasized.
    void showBytes(const QByteArray &bytes, qint64 offset, qint64 selected = 0);
    // The structure's field at the offset; nullopt: the file has none there.
    void setField(const std::optional<Field> &field);
    // The file's structure for the tree (nullptr: none) and the part at the caret (an index
    // into its regions, -1: none), which the tree selects.
    void setStructure(std::shared_ptr<const BinaryStructure> structure, int current);
    // A hint below the values, e.g. that the file's byte order mark is not shown.
    void setNote(const QString &note);
    // Whether values may be edited (not for read-only documents).
    void setEditable(bool editable);
    // The byte order "Automatic" uses: the file format's (BinaryStructure::byteOrder, or the
    // order a field's type names); nullopt: little endian.
    void setFormatByteOrder(std::optional<ByteOrder> order);
    // The byte order chosen in the box: 0 automatic, 1 little, 2 big endian (preferences).
    void setChosenByteOrder(int choice);
    // The byte order in use: the chosen one, or with "Automatic" the format's.
    ByteOrder byteOrder() const;
    // The shown value of a type ("" if it has none), for tests.
    QString value(InspectorType type) const;
    // The value of a format's row ("" if there is none), for tests.
    QString detail(const QString &label) const;
    // Whether the row of a type is emphasized (its size is the selection's), for tests.
    bool isEmphasized(InspectorType type) const;
    // A value typed for a type at the inspected offset: emits writeRequested; false if the
    // text is no such number. Also used by double click editing.
    bool editValue(InspectorType type, const QString &text);
    // A value typed for the structure's field; false if it is no number of the field's type.
    // A text field the format can write (Field::textEditable) takes any text: textEditRequested.
    bool editField(const QString &text);

    static QString typeName(InspectorType type);
    // The number type and byte order of a structure field's type ("UInt16 BE", "Float32 LE",
    // "UInt8"); nullopt for strings and other fields.
    static std::optional<std::pair<InspectorType, ByteOrder>> numberType(const QString &type, qint64 size);

signals:
    // New bytes for [offset, offset + bytes.size()), as typed by the user.
    void writeRequested(qint64 offset, const QByteArray &bytes);
    // New text for the text field at [start, end); the format adjusts its length and the sizes
    // around it.
    void textEditRequested(qint64 start, qint64 end, const QString &text);
    // A part of the structure clicked in the tree: the caret goes to [start, end).
    void regionActivated(qint64 start, qint64 end);

private:
    void refresh();
    void itemEdited(QTreeWidgetItem *item, int column);

    QComboBox *m_order;
    QTreeWidget *m_values;
    QLabel *m_offset;
    QTreeView *m_path;
    BinaryStructureModel *m_structure;
    int m_currentRegion = -1;
    bool m_selecting = false; // the tree follows the caret, not the other way round
    QLineEdit *m_fieldValue;
    QLabel *m_note;
    QByteArray m_bytes;
    qint64 m_offsetValue = -1;
    qint64 m_selected = 0;
    std::optional<Field> m_field;
    std::optional<ByteOrder> m_formatOrder;
    bool m_editable = true;
    bool m_refreshing = false;
};

} // namespace wplus

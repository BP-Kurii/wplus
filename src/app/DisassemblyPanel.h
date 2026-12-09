#pragma once

#include "core/ExecutableMap.h"
#include "core/PieceTable.h"
#include "core/ProgramSymbols.h"
#include "core/X86Disassembler.h"
#include "editor/HexView.h"

#include <QAbstractTableModel>
#include <QHash>
#include <QPointer>
#include <QTimer>
#include <QWidget>

#include <atomic>
#include <memory>
#include <optional>
#include <vector>

class QComboBox;
class QLabel;
class QToolButton;
class QTreeView;

namespace wplus {

class EditorView;

// The lines of View > Disassembly: instructions of one part of the file, with the names of
// functions as label rows and an empty row after each jump or return.
class DisassemblyModel : public QAbstractTableModel
{
    Q_OBJECT

public:
    enum Column { Address, Bytes, Instruction, Comment, ColumnCount };
    enum class Kind { Instruction, Label, Gap }; // no underlying type: lupdate loses the class after one
    struct Row
    {
        quint32 offset = 0; // from the listing's start
        quint8 length = 0;
        Kind kind = Kind::Instruction;
        X86::Flow flow = X86::Flow::Next;
        bool valid = false;
    };
    struct Listing
    {
        PieceTable text;              // the bytes when decoded
        qint64 start = 0, end = 0;    // file offsets
        quint64 address = 0;          // address of `start`
        X86::Mode mode = X86::Mode::Bits64;
        QString region;               // ".text", empty for a file without sections
        bool code = true;             // the region is executable
        std::optional<ExecutableMap> map;
        std::shared_ptr<const QHash<quint64, QString>> names; // address -> name
        std::vector<Row> rows;
    };

    using QAbstractTableModel::QAbstractTableModel;

    void setListing(Listing &&listing);
    const Listing &listing() const { return m_listing; }
    bool isEmpty() const { return m_listing.rows.empty(); }
    int instructionCount() const { return m_instructions; }

    // The instruction row with the byte at `offset`; -1 outside the listing.
    int rowOf(qint64 offset) const;
    const Row &row(int row) const { return m_listing.rows[size_t(row)]; }
    qint64 offsetAt(int row) const { return m_listing.start + qint64(m_listing.rows[size_t(row)].offset); }
    quint64 addressAt(int row) const { return m_listing.address + m_listing.rows[size_t(row)].offset; }
    X86::Instruction instructionAt(int row) const;
    // A file offset for an address of the program (or of the file, without sections).
    std::optional<qint64> offsetOfAddress(quint64 address) const;
    QString nameOf(quint64 address) const;
    // The address an instruction refers to besides its target: a memory operand, or a constant
    // that lies in the program's sections.
    std::optional<quint64> referencedAddress(const X86::Instruction &ins) const;
    // "address  bytes  instruction  ; comment", for copying.
    QString lineText(int row) const;

    int rowCount(const QModelIndex &parent = {}) const override;
    int columnCount(const QModelIndex &parent = {}) const override;
    QVariant data(const QModelIndex &index, int role) const override;
    QVariant headerData(int section, Qt::Orientation orientation, int role) const override;

private:
    QString addressText(quint64 address) const;
    QString instructionText(const X86::Instruction &ins) const;
    QString commentText(const X86::Instruction &ins) const;
    QString stringAt(quint64 address) const;

    Listing m_listing;
    int m_instructions = 0;
    int m_addressDigits = 8;
};

// View > Disassembly: x86/x64 instructions of the current document in a dock,
// decoded by our own decoder (X86Disassembler) on a worker thread. It follows the caret of
// the hex view: the part with the caret (a program's section, else up to 8 MB of the file)
// is swept linearly from its start, re-synchronized at the entry point, the functions the
// program or loaded labels name, and wherever the user said "Disassemble Here". Clicking a
// line selects its bytes; Enter (or a double-click) follows a jump or call (Back returns).
class DisassemblyPanel : public QWidget
{
    Q_OBJECT

public:
    explicit DisassemblyPanel(QWidget *parent = nullptr);
    ~DisassemblyPanel() override;

    void setView(EditorView *view); // nullptr: empty, no work
    EditorView *view() const { return m_view; }
    // The labels the user loaded for this document (View > Load Labels), by file offset.
    void setLabels(std::vector<HexView::Label> labels);
    // Decodes from `offset` on (it starts an instruction) and selects it.
    void disassembleAt(qint64 offset);
    // Enter: follows the jump, call or memory operand of the row; false if it has none.
    bool followTarget(int row);
    void goBack();
    bool isWorking() const { return m_working; }

    DisassemblyModel *model() const { return m_model; }
    QTreeView *list() const { return m_list; }
    QLabel *summary() const { return m_summary; }
    QComboBox *modeBox() const { return m_mode; }

signals:
    // Select these bytes in the document; `focus`: and go there (Enter on a line).
    void selectRequested(qint64 offset, qint64 length, bool focus);

private:
    void caretMoved();
    void documentEdited();
    // Shows the instruction at `offset`, decoding its part of the file first if needed.
    void show(qint64 offset, bool emitSelection);
    void decode(qint64 around, qint64 select, bool emitSelection);
    void finished();
    void selectRow(int row, bool emitSelection);
    void currentChanged(const QModelIndex &current);
    void activate(const QModelIndex &index);
    void updateSummary();
    void rebuildNames();
    void copySelection();
    std::optional<X86::Mode> mode(QString *reason) const;
    std::vector<qint64> anchorsIn(qint64 start, qint64 end) const;

    QComboBox *m_mode;
    QToolButton *m_back;
    QLabel *m_summary;
    QTreeView *m_list;
    DisassemblyModel *m_model;
    QPointer<EditorView> m_view;
    QMetaObject::Connection m_caretConnection, m_editConnection;
    QTimer m_editTimer;
    std::optional<ExecutableMap> m_map;
    std::vector<ProgramSymbol> m_programSymbols;
    std::vector<HexView::Label> m_labels;
    std::shared_ptr<QHash<quint64, QString>> m_names;
    std::vector<qint64> m_anchors; // "Disassemble Here", followed targets
    QList<qint64> m_history;
    std::shared_ptr<std::atomic_bool> m_cancelled;
    quint64 m_generation = 0;
    bool m_working = false;
    bool m_programmatic = false;
    qint64 m_pendingSelect = -1;
    bool m_pendingEmit = false;
    QString m_message;
};

} // namespace wplus

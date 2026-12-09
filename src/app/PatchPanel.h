#pragma once

#include "core/BytePatches.h"
#include "core/ExecutableMap.h"

#include <QPointer>
#include <QWidget>

#include <atomic>
#include <functional>
#include <memory>

class QLabel;
class QTimer;
class QToolButton;
class QTreeWidget;

namespace wplus {

class Document;
class EditorView;

// View → Patches: the bytes of the current document that differ from the file on
// disk, at the same offsets, as a list (offset, address in programs, old and new bytes);
// export as IDA .dif or IPS, import of both (applied as one undo step), revert of chosen rows.
// Compares on a worker thread, only the parts of the document that were edited; follows edits
// half a second later. Made when first shown.
class PatchPanel : public QWidget
{
    Q_OBJECT

public:
    explicit PatchPanel(QWidget *parent = nullptr);
    ~PatchPanel() override;

    void setView(EditorView *view); // nullptr: empty, no work
    EditorView *view() const { return m_view; }
    void refresh();
    bool isComparing() const { return m_comparing; }
    const PatchList &patches() const { return m_list; }

    // The files; false with a reason in `error`.
    bool exportDif(const QString &path, QString *error) const;
    bool exportIps(const QString &path, QString *error) const;
    // Applies an IDA .dif or IPS file to the document. `mismatches` gets the number of bytes
    // whose old value in a .dif differs from the document (they are patched anyway).
    bool importPatches(const QString &path, QString *error, qint64 *mismatches = nullptr);
    // Puts the original bytes of these patches (indexes into patches()) back.
    void revert(const QList<int> &indexes);

    // Why `document` cannot be compared with its file, or empty.
    static QString unsupportedReason(const Document *document);
    // Compares `document` with its file on a worker thread; `done` on the GUI thread (nullopt:
    // cancelled or the file cannot be read, `readable` false then). Also for the command line.
    static void compareWithDisk(const Document *document, std::shared_ptr<std::atomic_bool> cancelled,
                                std::function<void(std::optional<PatchList> list, bool readable)> done);

    QTreeWidget *list() const { return m_tree; }
    QLabel *summary() const { return m_summary; }

signals:
    void jumpRequested(qint64 offset, qint64 length);

private:
    QString unsupportedReason() const;
    qint64 bomSize() const;
    void cancel();
    void showList();
    void chooseExport(bool ips);
    void chooseImport();

    QLabel *m_summary;
    QTreeWidget *m_tree;
    QToolButton *m_import;
    QToolButton *m_export;
    QToolButton *m_revert;
    QTimer *m_delay;
    QPointer<EditorView> m_view;
    QMetaObject::Connection m_changed;
    PatchList m_list;
    std::optional<ExecutableMap> m_map;
    std::shared_ptr<std::atomic_bool> m_cancelled;
    quint64 m_generation = 0;
    bool m_comparing = false;
};

} // namespace wplus

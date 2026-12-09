#pragma once

#include "core/Yara.h"

#include <QPointer>
#include <QWidget>

#include <atomic>
#include <memory>

class QCheckBox;
class QComboBox;
class QLabel;
class QPushButton;
class QToolButton;
class QTreeWidget;
class QTreeWidgetItem;

namespace wplus {

class EditorView;

// Search > YARA Rules: runs YARA rules over the current document and lists the
// rules that match with their strings' matches. The rules come from an open YARA document
// (with its unsaved changes), from the folder <data>/yara or from a file the user picks.
// Compiled on the GUI thread, scanned on a worker over a snapshot; never on edits.
class YaraPanel : public QWidget
{
    Q_OBJECT

public:
    explicit YaraPanel(const QString &rulesFolder, QWidget *parent = nullptr);
    ~YaraPanel() override;

    // The document the rules run over (nullptr: none).
    void setView(EditorView *view);
    EditorView *view() const { return m_view; }
    // Open documents with YARA rules, offered first in the list of rules.
    void setRuleViews(const QList<EditorView *> &views);
    // Selects these rules (an open document) in the list.
    void selectRules(EditorView *view);
    // A rules file (also remembered in the list).
    void selectRulesFile(const QString &path);
    QStringList recentFiles() const { return m_recent; }
    void setRecentFiles(const QStringList &files);

    void scan();
    bool isScanning() const { return m_scanning; }
    QTreeWidget *tree() const { return m_tree; }
    QLabel *summary() const { return m_summary; }
    QComboBox *rulesBox() const { return m_rules; }
    const Yara::ScanResult &result() const { return m_result; }
    const QList<Yara::Problem> &problems() const { return m_problems; }

signals:
    void jumpRequested(qint64 offset, qint64 length);
    // A problem of the rules: their document (or file) at that byte.
    void ruleLocationRequested(EditorView *view, const QString &path, qint64 offset);
    void highlightRequested(const std::vector<std::pair<qint64, qint64>> &ranges);
    void recentFilesChanged(const QStringList &files);
    void finished();

private:
    struct Source
    {
        QPointer<EditorView> view;
        QString path;
    };
    void fillRules(const Source &select);
    Source currentSource() const;
    void browse();
    void cancel();
    void display();
    void addRuleItem(const Yara::RuleResult &rule);

    QString m_folder;
    QPointer<EditorView> m_view;
    QList<QPointer<EditorView>> m_ruleViews;
    QStringList m_recent;
    QComboBox *m_rules;
    QToolButton *m_browse;
    QPushButton *m_scan;
    QCheckBox *m_showAll;
    QPushButton *m_highlight;
    QLabel *m_summary;
    QTreeWidget *m_tree;
    Yara::ScanResult m_result;
    QList<Yara::Problem> m_problems;
    Source m_scannedRules;
    int m_ruleCount = 0;
    qint64 m_scannedSize = 0;
    qint64 m_elapsed = 0;
    std::shared_ptr<std::atomic_bool> m_cancel;
    quint64 m_generation = 0;
    bool m_scanning = false;
};

} // namespace wplus

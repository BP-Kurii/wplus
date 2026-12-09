#pragma once

#include <QFrame>
#include <QPointer>
#include <QString>
#include <QStringList>

#include <vector>

class QAction;
class QLineEdit;
class QTreeWidget;

namespace wplus {

// View > Command Palette (Ctrl+Shift+P): every command of the menus (and the
// plugins' shortcuts without a menu entry) by typing a part of its name. Recently used
// commands come first. A popup at the top of the window; Enter runs, Esc closes.
class CommandPalette : public QFrame
{
    Q_OBJECT

public:
    struct Entry
    {
        QString id;       // the command's id (its QAction's object name)
        QString path;     // "Edit › Line Operations › Sort Lines Ascending"
        QString shortcut; // as shown, may be empty
        QPointer<QAction> action;
    };

    explicit CommandPalette(QWidget *window);

    // The commands to choose from and the ids of the recently used ones (most recent first).
    void setEntries(std::vector<Entry> entries, const QStringList &recent);
    void popup();

    // How well `query` matches a command: every word of it must be in the shown path (or in
    // the id, "sortLinesAscending" read as "sort lines ascending"), as text or as the initials
    // of words ("sla"). Higher is better; -1: no match.
    static int score(const QString &path, const QString &id, const QString &query);

    QLineEdit *filterEdit() const { return m_filter; }
    QTreeWidget *list() const { return m_list; }
    void runCurrent();

signals:
    void commandRun(const QString &id);

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    void refill();

    QLineEdit *m_filter;
    QTreeWidget *m_list;
    std::vector<Entry> m_entries;
    QStringList m_recent;
};

} // namespace wplus

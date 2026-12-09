#pragma once

#include <QDialog>
#include <QList>

class QLineEdit;
class QPushButton;
class QTreeWidget;

namespace wplus {

class DocumentTabs;

// Window → More Windows...: all open documents with a filter, sortable by column;
// switches to one or closes several at once (like Notepad++ "Windows...").
class WindowsDialog : public QDialog
{
    Q_OBJECT

public:
    WindowsDialog(DocumentTabs *tabs, QWidget *parent = nullptr);

    QLineEdit *filterEdit() const { return m_filter; }
    QTreeWidget *list() const { return m_list; }
    // Fills the list again (after documents were closed).
    void refresh();

signals:
    // The selected pages to close; the window asks about unsaved changes.
    void closeRequested(const QList<QWidget *> &pages);

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    void applyFilter();
    void activateSelected();
    QList<QWidget *> selectedPages() const;
    void updateButtons();

    DocumentTabs *m_tabs;
    QLineEdit *m_filter;
    QTreeWidget *m_list;
    QPushButton *m_activate;
    QPushButton *m_close;
};

} // namespace wplus

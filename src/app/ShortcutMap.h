#pragma once

#include <QKeySequence>
#include <QKeySequenceEdit>
#include <QList>
#include <QMap>
#include <QObject>
#include <QPointer>
#include <QString>

#include <vector>

class QAction;
class QMenuBar;

namespace wplus {

// Keyboard shortcuts: every command of the menu bar that has an object name can
// get a shortcut of the user's. The object name is the command's id, so a shortcut stays
// with its command when the UI language changes. The defaults are the shortcuts the
// commands had when they were first seen. Commands added later (a format's commands, API
// requests, plugins) get the user's shortcut as soon as they appear in a menu.
class ShortcutMap : public QObject
{
    Q_OBJECT

public:
    struct Command
    {
        QString id;
        QString path;                 // "Edit › Copy"
        QAction *action = nullptr;
        QList<QKeySequence> defaults; // the command's own shortcuts
    };

    explicit ShortcutMap(QMenuBar *bar, QObject *parent = nullptr);

    // The user's shortcuts: id -> PortableText, "" for none. Applied at once.
    void setCustom(const QMap<QString, QString> &custom);
    void apply();

    // The commands in menu order; menus marked dynamic (recent files, ...) are left out.
    static std::vector<Command> commands(const QMenuBar *bar);
    static void markDynamic(QObject *menu);
    static QList<QKeySequence> defaultsOf(QAction *action);
    static QString displayText(const QString &menuText); // "&Open...\tCtrl+O" -> "Open..."

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    QPointer<QMenuBar> m_bar;
    QMap<QString, QString> m_custom;
    bool m_scheduled = false;
};

// A key field for the shortcut of one command, for settings pages of plugins
// (PluginHost::createShortcutEdit). In Preferences it is tied to the Keyboard
// Shortcuts page (same value, conflicts removed there); without that page it saves its key
// itself (store()).
class ShortcutEdit : public QKeySequenceEdit
{
    Q_OBJECT

public:
    explicit ShortcutEdit(QAction *action, QWidget *parent = nullptr);

    QString commandId() const { return m_id; }
    void showKey(const QKeySequence &key); // without keySequenceChanged()
    bool isTied() const { return m_tied; }
    void setTied(bool tied) { m_tied = tied; }
    // Writes the key into the user's shortcuts (id -> PortableText, "" for none).
    void store(QMap<QString, QString> &shortcuts) const;

private:
    QString m_id;
    QList<QKeySequence> m_defaults;
    bool m_tied = false;
};

} // namespace wplus

#include "ShortcutMap.h"

#include <QAction>
#include <QMenu>
#include <QMenuBar>
#include <QEvent>
#include <QSignalBlocker>
#include <QTimer>
#include <QVariant>

namespace wplus {

namespace {

const char *const kDefaults = "wplusDefaultShortcuts";
const char *const kDynamic = "wplusDynamicMenu";
const char *const kPath = "wplusShortcutPath"; // a command without a menu entry: its path

void collect(const QMenu *menu, const QString &path, std::vector<ShortcutMap::Command> &out)
{
    if (menu->property(kDynamic).toBool())
        return;
    for (QAction *action : menu->actions()) {
        if (action->isSeparator())
            continue;
        const QString text = ShortcutMap::displayText(action->text());
        const QString here = path.isEmpty() ? text : path + QStringLiteral(" › ") + text;
        if (const QMenu *sub = action->menu()) {
            collect(sub, here, out);
            continue;
        }
        if (action->objectName().isEmpty() || text.isEmpty())
            continue;
        // The same command can be in two menus (e.g. a format's commands): listed once.
        if (std::any_of(out.begin(), out.end(), [&](const ShortcutMap::Command &c) { return c.id == action->objectName(); }))
            continue;
        out.push_back({action->objectName(), here, action, ShortcutMap::defaultsOf(action)});
    }
}

} // namespace

QString ShortcutMap::displayText(const QString &menuText)
{
    QString text = menuText.section(QLatin1Char('\t'), 0, 0);
    QString result;
    for (qsizetype i = 0; i < text.size(); ++i) {
        if (text[i] == QLatin1Char('&') && i + 1 < text.size()) {
            ++i; // "&&" is one "&", "&O" is "O"
        }
        result += text[i];
    }
    return result.trimmed();
}

QList<QKeySequence> ShortcutMap::defaultsOf(QAction *action)
{
    const QVariant stored = action->property(kDefaults);
    if (stored.isValid())
        return QKeySequence::listFromString(stored.toString(), QKeySequence::PortableText);
    const QList<QKeySequence> defaults = action->shortcuts();
    action->setProperty(kDefaults, QKeySequence::listToString(defaults, QKeySequence::PortableText));
    return defaults;
}

void ShortcutMap::markDynamic(QObject *menu)
{
    menu->setProperty(kDynamic, true);
}

std::vector<ShortcutMap::Command> ShortcutMap::commands(const QMenuBar *bar)
{
    std::vector<Command> out;
    for (QAction *action : bar->actions()) {
        if (const QMenu *menu = action->menu())
            collect(menu, displayText(action->text()), out);
    }
    // Shortcuts without a menu entry (plugins' addShortcut): actions of the window with a path.
    if (const QWidget *window = bar->window(); window && window != bar) {
        for (QAction *action : window->actions()) {
            const QStringList path = action->property(kPath).toStringList();
            if (path.isEmpty() || action->objectName().isEmpty()
                || std::any_of(out.begin(), out.end(), [&](const Command &c) { return c.id == action->objectName(); }))
                continue;
            QStringList shown;
            for (const QString &part : path)
                shown << displayText(part);
            out.push_back({action->objectName(), shown.join(QStringLiteral(" › ")), action, defaultsOf(action)});
        }
    }
    return out;
}

ShortcutMap::ShortcutMap(QMenuBar *bar, QObject *parent)
    : QObject(parent)
    , m_bar(bar)
{
    bar->installEventFilter(this);
    if (QWidget *window = bar->window(); window && window != bar)
        window->installEventFilter(this); // plugins' shortcuts without a menu entry
}

void ShortcutMap::setCustom(const QMap<QString, QString> &custom)
{
    m_custom = custom;
    apply();
}

void ShortcutMap::apply()
{
    m_scheduled = false;
    if (!m_bar)
        return;
    for (const Command &command : commands(m_bar)) {
        const auto it = m_custom.find(command.id);
        QList<QKeySequence> wanted = command.defaults;
        if (it != m_custom.end()) {
            wanted.clear();
            if (!it->isEmpty())
                wanted << QKeySequence::fromString(*it, QKeySequence::PortableText);
        }
        if (command.action->shortcuts() != wanted)
            command.action->setShortcuts(wanted);
    }
    // Menus that get commands later (sub-menus too): watched for new entries.
    const auto watch = [this](auto &self, QWidget *widget) -> void {
        for (QAction *action : widget->actions()) {
            if (QMenu *menu = action->menu()) {
                if (!menu->property("wplusShortcutsWatched").toBool()) {
                    menu->setProperty("wplusShortcutsWatched", true);
                    menu->installEventFilter(this);
                }
                self(self, menu);
            }
        }
    };
    watch(watch, m_bar);
}

bool ShortcutMap::eventFilter(QObject *watched, QEvent *event)
{
    if (event->type() == QEvent::ActionAdded && !m_scheduled) {
        m_scheduled = true;
        QTimer::singleShot(0, this, &ShortcutMap::apply);
    }
    return QObject::eventFilter(watched, event);
}

ShortcutEdit::ShortcutEdit(QAction *action, QWidget *parent)
    : QKeySequenceEdit(parent)
{
    setMaximumSequenceLength(1);
    setClearButtonEnabled(true);
    if (action) {
        m_id = action->objectName();
        m_defaults = ShortcutMap::defaultsOf(action);
        setKeySequence(action->shortcut());
    }
    setEnabled(!m_id.isEmpty());
}

void ShortcutEdit::showKey(const QKeySequence &key)
{
    const QSignalBlocker block(this);
    setKeySequence(key);
}

void ShortcutEdit::store(QMap<QString, QString> &shortcuts) const
{
    if (m_id.isEmpty())
        return;
    const QKeySequence key = keySequence();
    if (m_defaults == QList<QKeySequence>{key} || (key.isEmpty() && m_defaults.isEmpty()))
        shortcuts.remove(m_id);
    else
        shortcuts.insert(m_id, key.toString(QKeySequence::PortableText));
}

} // namespace wplus

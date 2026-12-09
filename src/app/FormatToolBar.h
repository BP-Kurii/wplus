#pragma once

#include <wplus/PluginApi.h>

#include <QPointer>
#include <QTimer>
#include <QToolBar>

#include <functional>
#include <vector>

class QMenu;

namespace wplus {

class EditorView;
class FormatPlugin;

// The Format toolbar and menu: the formatting commands of the current editor's
// format (e.g. bold, headings and lists for Markdown). Checkable commands show what the
// selection has, so a bold selection shows "Bold" pressed. Hidden for formats without
// commands. Icons the theme does not have are drawn from the command's symbol.
class FormatToolBar : public QToolBar
{
    Q_OBJECT

public:
    FormatToolBar(QMenu *menu, QWidget *parent = nullptr);

    // The editor the commands work on (nullptr: none). Call again when its format changes.
    void setView(EditorView *view);
    // The toolbar is shown (when the format has commands) or hidden by the user's setting.
    void setAllowed(bool allowed);
    QAction *commandAction(const QString &id) const;
    // Builds the actions again, e.g. for another icon theme.
    void reload();
    // Updates checked and enabled states now (normally a moment after each caret move or edit).
    void refreshStates();
    // Commands of the window for some formats (Sort Keys for JSON, YAML and INI): shown
    // after the format's own commands when `applies` says so. The property "wplusSymbol" of an
    // action names its drawn icon (symbolIcon), so it follows the palette.
    // Commands of w+ itself for some formats (e.g. Sort Keys, CSV sorting): `applies` says per
    // action whether it is shown for a format.
    void setHostActions(const QList<QAction *> &actions, std::function<bool(const FormatPlugin *, const QAction *)> applies);

    // An icon drawn from a symbol: short text such as "H1", or one of "list", "numbered",
    // "task", "quote", "code", "link", "codeblock", "image", "table", "spelling".
    static QIcon symbolIcon(const QString &symbol, const QColor &color);
    // The drop-down next to a command (1.23), or nullptr.
    QMenu *dropDown(const QString &id) const;
    // Asks for the file of a variant with a file filter; tests replace it (no dialogs).
    using FileChooser = std::function<QString(QWidget *parent, const QString &title, const QString &folder, const QString &filter)>;
    static void setFileChooser(FileChooser chooser);
    // Asks for the values of a variant with a form (1.49) and returns the full id for
    // applyCommand, or an empty string when cancelled; tests replace it (no dialogs).
    using FormAsker = std::function<QString(QWidget *parent, const FormatCommandForm &form,
                                            const std::function<std::optional<QString>(const QString &id)> &preview)>;
    static void setFormAsker(FormAsker asker);

protected:
    // A new palette (e.g. Windows switched to dark mode) redraws the icons.
    void changeEvent(QEvent *event) override;

private:
    void rebuild();
    void scheduleRefresh();
    void applyVariant(const FormatCommandVariant &variant);

    QMenu *m_menu;
    QPointer<EditorView> m_view;
    FormatPlugin *m_format = nullptr;
    QList<QAction *> m_hostActions;
    std::function<bool(const FormatPlugin *, const QAction *)> m_hostApplies;
    QList<QAction *> m_shownHostActions;
    bool m_hostShown = false;
    std::vector<std::pair<QString, QAction *>> m_actions;
    std::vector<std::pair<QString, QMenu *>> m_dropDowns;
    std::vector<FormatCommandForm> m_forms; // of the current format's variants (1.49)
    std::vector<QMetaObject::Connection> m_connections;
    QTimer m_refreshTimer;
    bool m_allowed = true;
    bool m_built = false;
};

} // namespace wplus

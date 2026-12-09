#include "CompareActions.h"

#include "ComparePage.h"

#include <QAction>
#include <QActionGroup>
#include <QMenu>
#include <QMenuBar>

namespace wplus {

CompareActions::CompareActions(std::function<ComparePage *()> current, QMenuBar *menuBar, QAction *before, QWidget *parent)
    : QObject(parent)
    , m_current(std::move(current))
    , m_parent(parent)
    , m_menu(new QMenu(tr("Pa&rallel"), parent)) // P is "Plugins"
{
    m_menu->setObjectName(QStringLiteral("parallelMenu"));
    menuBar->insertMenu(before, m_menu);
    const auto make = [this](const char *name, const QString &text, const QKeySequence &shortcut, auto slot) {
        QAction *action = m_menu->addAction(text);
        action->setObjectName(QString::fromLatin1(name));
        action->setShortcut(shortcut);
        connect(action, &QAction::triggered, this, slot);
        return action;
    };
    const auto withPage = [this](auto call) {
        return [this, call] {
            if (ComparePage *page = m_current())
                call(page);
        };
    };
    m_next = make("nextDifference", tr("&Next Difference"), QKeySequence(Qt::ALT | Qt::Key_Down),
                  withPage([](ComparePage *p) { p->gotoDifference(1); }));
    m_previous = make("previousDifference", tr("&Previous Difference"), QKeySequence(Qt::ALT | Qt::Key_Up),
                      withPage([](ComparePage *p) { p->gotoDifference(-1); }));
    m_first = make("firstDifference", tr("&First Difference"), QKeySequence(Qt::ALT | Qt::Key_Home),
                   withPage([](ComparePage *p) { p->gotoFirstDifference(); }));
    m_last = make("lastDifference", tr("&Last Difference"), QKeySequence(Qt::ALT | Qt::Key_End),
                  withPage([](ComparePage *p) { p->gotoLastDifference(); }));
    m_menu->addSeparator();
    // WinMerge's keys: Ctrl+Left/Right stay word-wise caret movement in the editor.
    m_copyRight = make("copyToRight", tr("Copy to &Right"), QKeySequence(Qt::ALT | Qt::Key_Right),
                       withPage([](ComparePage *p) { p->copyToOtherSide(true); }));
    m_copyLeft = make("copyToLeft", tr("Copy to L&eft"), QKeySequence(Qt::ALT | Qt::Key_Left),
                      withPage([](ComparePage *p) { p->copyToOtherSide(false); }));
    m_copyAllRight = make("copyAllToRight", tr("Copy All to Ri&ght"), {}, withPage([](ComparePage *p) { p->copyToOtherSide(true, true); }));
    m_copyAllLeft = make("copyAllToLeft", tr("Copy All to Le&ft"), {}, withPage([](ComparePage *p) { p->copyToOtherSide(false, true); }));
    m_menu->addSeparator();

    QMenu *whitespace = m_menu->addMenu(tr("&Whitespace"));
    m_whitespace = new QActionGroup(this);
    const std::pair<DiffOptions::Whitespace, QString> modes[] = {
        {DiffOptions::Whitespace::Compare, tr("&Compare")},
        {DiffOptions::Whitespace::IgnoreChanges, tr("Ignore &Changes")},
        {DiffOptions::Whitespace::IgnoreAll, tr("Ignore &All")},
    };
    for (const auto &[mode, text] : modes) {
        QAction *action = whitespace->addAction(text);
        action->setObjectName(QStringLiteral("whitespace:%1").arg(int(mode)));
        action->setCheckable(true);
        action->setData(int(mode));
        m_whitespace->addAction(action);
        connect(action, &QAction::triggered, this, [this, mode] {
            if (ComparePage *page = m_current()) {
                DiffOptions options = page->options();
                options.whitespace = mode;
                page->setOptions(options);
            }
        });
    }
    m_ignoreCase = make("ignoreCase", tr("Ignore C&ase"), {}, [this](bool on) {
        if (ComparePage *page = m_current()) {
            DiffOptions options = page->options();
            options.ignoreCase = on;
            page->setOptions(options);
        }
    });
    m_ignoreCase->setCheckable(true);
    m_ignoreLineEndings = make("ignoreLineEndings", tr("Ignore Line &Endings"), {}, [this](bool on) {
        if (ComparePage *page = m_current()) {
            DiffOptions options = page->options();
            options.ignoreLineEndings = on;
            page->setOptions(options);
        }
    });
    m_ignoreLineEndings->setCheckable(true);
    m_menu->addSeparator();
    // JSON and XML: compare indented copies.
    m_formatted = make("compareFormatted", tr("Compare &Formatted"), {}, [this](bool on) {
        if (ComparePage *page = m_current())
            page->setFormatted(on, page->sortsKeys());
        update();
    });
    m_formatted->setCheckable(true);
    m_sortKeys = make("compareSortKeys", tr("Ignore the &Order of Keys"), {}, [this](bool on) {
        if (ComparePage *page = m_current())
            page->setFormatted(on || page->isFormatted(), on);
        update();
    });
    m_sortKeys->setCheckable(true);
    m_menu->addSeparator();
    // Binary files: byte by byte in hex views.
    m_bytes = make("compareBytes", tr("Compare &Bytes (Hex)"), {}, [this](bool on) {
        if (ComparePage *page = m_current())
            page->setByteMode(on);
        update();
    });
    m_bytes->setCheckable(true);
    m_alignBytes = make("alignBytes", tr("Find &Inserted and Removed Bytes"), {}, [this](bool on) {
        if (ComparePage *page = m_current())
            page->setAlignBytes(on);
    });
    m_alignBytes->setCheckable(true);
    m_menu->addSeparator();
    m_recompare = make("recompare", tr("&Compare Again"), QKeySequence(Qt::Key_F5), withPage([](ComparePage *p) { p->recompare(); }));
    m_swap = make("swapSides", tr("&Swap Sides"), {}, withPage([](ComparePage *p) { p->swapSides(); }));
    update();
}

void CompareActions::update()
{
    ComparePage *page = m_current();
    m_menu->menuAction()->setVisible(page != nullptr);
    // Without a compare tab the shortcuts (Alt+arrows, F5) do nothing and stay free.
    for (QAction *action : m_menu->actions())
        action->setEnabled(page != nullptr);
    if (!page)
        return;
    const DiffOptions &options = page->options();
    for (QAction *action : m_whitespace->actions())
        action->setChecked(action->data().toInt() == int(options.whitespace));
    m_ignoreCase->setChecked(options.ignoreCase);
    m_ignoreLineEndings->setChecked(options.ignoreLineEndings);
    m_formatted->setEnabled(page->canFormat());
    m_formatted->setChecked(page->isFormatted());
    m_sortKeys->setEnabled(page->canFormat());
    m_sortKeys->setChecked(page->sortsKeys());
    // Text options mean nothing to bytes.
    const bool bytes = page->isByteMode();
    for (QAction *action : m_whitespace->actions())
        action->setEnabled(!bytes);
    m_ignoreCase->setEnabled(!bytes);
    m_ignoreLineEndings->setEnabled(!bytes);
    m_formatted->setEnabled(!bytes && page->canFormat());
    m_sortKeys->setEnabled(!bytes && page->canFormat());
    m_bytes->setChecked(bytes);
    m_alignBytes->setEnabled(bytes);
    m_alignBytes->setChecked(page->alignsBytes());
}

} // namespace wplus

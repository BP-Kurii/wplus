#pragma once

#include <QStringList>
#include <QWidget>

#include <functional>

class QCheckBox;
class QListWidget;
class QMimeData;
class QPushButton;

namespace wplus {

// The clipboard history: the last texts copied or cut in w+, newest first. Kept
// in memory only, never written to disk. Copies by other programs are never recorded
// (user's decision 2026-11-12: a password copied from KeePass must not end up here, also
// when the program does not mark it).
class ClipboardHistory : public QObject
{
    Q_OBJECT

public:
    explicit ClipboardHistory(QObject *parent = nullptr);

    const QStringList &entries() const { return m_entries; }
    void setLimit(int limit);
    void remove(int index);
    void clear();
    // Records `text` as the newest entry (an equal older one moves to the top).
    void add(const QString &text);

    // True if the owner of the clipboard asked clipboard tools to ignore it.
    static bool excluded(const QMimeData *data);
    // Whether a clipboard change is recorded: only text that w+ put there itself.
    static bool shouldRecord(bool ownedByW, const QMimeData *data);
    // Who put the text on the clipboard: QClipboard::ownsClipboard() (Windows, X11,
    // Wayland). Tests on the offscreen platform, which knows no owner, set their own.
    static void setOwnershipCheck(std::function<bool()> check);
    // Texts longer than this are not recorded.
    static constexpr qsizetype kMaxEntryLength = 1024 * 1024;

signals:
    void changed();

private:
    void clipboardChanged();

    QStringList m_entries;
    int m_limit = 30;
};

// Edit → Clipboard History: the entries, double click inserts one.
class ClipboardPanel : public QWidget
{
    Q_OBJECT

public:
    ClipboardPanel(ClipboardHistory *history, QWidget *parent = nullptr);

    QListWidget *list() const { return m_list; }
    // One line for an entry: the start of the text, line breaks as ⏎.
    static QString shortened(const QString &text, int length = 80);

signals:
    void insertRequested(const QString &text);

private:
    void refill();
    void insertCurrent();

    ClipboardHistory *m_history;
    QListWidget *m_list;
    QPushButton *m_insert;
    QPushButton *m_remove;
    QPushButton *m_clear;
};

} // namespace wplus

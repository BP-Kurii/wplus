#pragma once

#include <wplus/SecretMask.h>

#include <QJsonObject>
#include <QObject>
#include <QString>

#include <functional>
#include <optional>
#include <utility>

namespace wplus {

class AppSettings;
class Document;
class EditorView;
class MainWindow;

// The window's half of the command line: answers the commands of src/cli/CliSpec.cpp
// that the running w+ receives through SingleInstance. Refuses everything while remote control is
// switched off; masks passwords and BadWord-hidden words in text that leaves w+ (setting
// remoteMask) and puts the placeholders back in text that comes in; shows each command in the
// status bar.
class RemoteControl : public QObject
{
    Q_OBJECT

public:
    RemoteControl(MainWindow *window, AppSettings *settings);

    using Reply = std::function<void(const QJsonObject &answer)>;
    // {"command": id, "args": {...}, "cwd": folder} -> {"ok": true, "result": ...} or
    // {"ok": false, "error": text, "refused": true if remote control is off or the user said no}.
    // `alive`: whether the command line still waits (watch stops when it went away); none: always.
    void handle(const QJsonObject &request, const Reply &reply, std::function<bool()> alive = {});
    // The same, waiting for the answer (tests).
    QJsonObject call(const QString &command, const QJsonObject &args = {}, const QString &cwd = {});
    // The same for commands that send events first (watch); `events` gets them.
    QJsonObject call(const QString &command, const QJsonObject &args, const QString &cwd,
                     const std::function<void(const QJsonObject &event)> &events);

    // Every command id the window answers (tst_cli: the same as CliSpec's remote commands).
    static QStringList commandIds();

    // Text on its way out: secrets as placeholders, BadWord-hidden words as '*' (if remoteMask).
    QString maskText(const QString &text);
    // Text coming in: placeholders back to their values.
    QString unmaskText(const QString &text) const;

    // Asks the user (tests answer here instead of a dialog).
    using Confirm = std::function<bool(const QString &question)>;
    void setConfirm(Confirm confirm) { m_confirm = std::move(confirm); }
    QStringList busyWith() const; // what still runs in the background (wait --idle)

    struct Call; // one command's arguments and answer (RemoteControlCall.h)

private:
    using Handler = QJsonObject (RemoteControl::*)(Call &call);

    QJsonObject context(Call &call);
    QJsonObject docList(Call &call);
    QJsonObject docInfo(Call &call);
    QJsonObject docRead(Call &call);
    QJsonObject docOpen(Call &call);
    QJsonObject docNew(Call &call);
    QJsonObject docActivate(Call &call);
    QJsonObject docSave(Call &call);
    QJsonObject docClose(Call &call);
    QJsonObject editCaret(Call &call);
    QJsonObject editSelect(Call &call);
    QJsonObject editSelection(Call &call);
    QJsonObject editInsert(Call &call);
    QJsonObject editReplace(Call &call);
    QJsonObject editClipboard(Call &call); // copy, cut, paste, undo, redo
    QJsonObject editScroll(Call &call);
    QJsonObject viewMode(Call &call);
    QJsonObject viewLanguage(Call &call);
    QJsonObject viewLanguages(Call &call);
    QJsonObject viewZoom(Call &call);
    QJsonObject run(Call &call);
    QJsonObject settingsGet(Call &call);
    QJsonObject settingsSet(Call &call); // set and reset
    QJsonObject settingsTemporary(Call &call); // revert and keep
    QJsonObject profileList(Call &call);
    QJsonObject profileShow(Call &call);
    QJsonObject profileSave(Call &call);
    QJsonObject profileLoad(Call &call);
    QJsonObject profileDelete(Call &call);
    QJsonObject restoreList(Call &call);
    QJsonObject restoreCreate(Call &call);
    QJsonObject restoreApply(Call &call);
    QJsonObject restoreDelete(Call &call);
    // Phase 3, in RemoteControlTools.cpp.
    QJsonObject issuesSyntax(Call &call);
    QJsonObject issuesSpelling(Call &call);
    QJsonObject spellCheck(Call &call);
    QJsonObject searchFind(Call &call); // find and files
    QJsonObject searchReplace(Call &call);
    QJsonObject compareOpen(Call &call);
    QJsonObject compareDiff(Call &call);
    QJsonObject compareGo(Call &call); // next and prev
    QJsonObject compareCopy(Call &call);
    QJsonObject bytesRead(Call &call);
    QJsonObject bytesWrite(Call &call);
    QJsonObject reMap(Call &call);
    QJsonObject reStrings(Call &call);
    QJsonObject reEntropy(Call &call);
    QJsonObject reDisasm(Call &call);
    QJsonObject reYara(Call &call);
    QJsonObject rePatches(Call &call);
    QJsonObject reStructure(Call &call);
    QJsonObject reTemplate(Call &call);
    QJsonObject pluginList(Call &call);
    QJsonObject pluginRun(Call &call);
    // (RemoteControlSession.cpp)
    QJsonObject docStructure(Call &call); // doc.outline and doc.query
    QJsonObject propose(Call &call);
    QJsonObject point(Call &call);
    QJsonObject screenshot(Call &call);
    QJsonObject wait(Call &call);
    QJsonObject watch(Call &call);
    QJsonObject quit(Call &call);
    // The comparison a command means (--compare, the active tab, or the only one).
    class ComparePage *compareTarget(Call &call);

    static const std::vector<std::pair<QString, Handler>> &handlers();
    // The document a command means (--doc or the active tab); nullptr with call.error set.
    EditorView *target(Call &call, int *tabIndex = nullptr);
    EditorView *editableTarget(Call &call);
    // A range from --lines/--from/--to/--offset/--length/--all; nullopt if none was given (or wrong:
    // call.error set).
    std::optional<std::pair<qint64, qint64>> range(Call &call, const Document &document);
    QJsonObject position(const Document &document, qint64 offset) const;
    QJsonObject documentSummary(EditorView *view) const;
    QString decoded(const Document &document, qint64 start, qint64 end) const;
    // Pieces of a document without the names around them (an outline's keys, a query's values):
    // the secrets of the whole document (up to 16 MiB) are learnt first, then replaced in `pieces`
    // wherever they appear ("hunter2secret" alone is no "password: ...").
    void maskPieces(const Document &document, QStringList &pieces);
    bool confirm(const QString &question);

    MainWindow *m_window;
    AppSettings *m_settings;
    SecretMask m_secrets; // the placeholders of this session (values only in memory)
    Confirm m_confirm;
};

} // namespace wplus

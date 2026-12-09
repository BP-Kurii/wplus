#pragma once

#include <QMap>
#include <QString>
#include <QStringList>

#include <vector>

namespace speech {

// A voice command the user defined in JSON (<data>/speech/commands/*.json), or one another
// plugin offers (plugin API 1.47, VoiceCommandProvider)..
struct CustomCommand
{
    enum class Action {
        Command, // run a w+ command: `command` is its id or its menu name ("save", "Speichern unter")
        Steps,   // spoken commands one after another, as if said: `steps`
        Insert,  // insert `text` at the caret
        Plugin,  // another plugin's command: `command` is its id, `provider` the plugin
    };
    QStringList phrases;  // what is said; "{name}" stands for any words
    Action action = Action::Command;
    QString command;
    QStringList steps;
    QString text;
    bool dictation = false; // also a sentence of its own while dictating (Insert, Command)
    QString language;       // "de", "en"; empty: any
    int provider = -1;      // Plugin: the index of the plugin's provider
    QString file;           // where it was defined, for messages
};

struct CustomMatch
{
    const CustomCommand *command = nullptr;
    QMap<QString, QString> values; // the words said for each {name}
};

class CustomCommands
{
public:
    // A file holds {"commands": [...]}, an array of commands, or one command:
    //   {"say": ["Feierabend", "Schluss für heute"], "do": ["Alles speichern", "Alle schließen"]}
    //   {"say": "Sichern", "command": "save"}
    //   {"say": "Ticket {nummer}", "insert": "JIRA-{nummer}", "dictation": true}
    // Mistakes go to `problems` ("file: what"); the commands without mistakes are kept.
    static std::vector<CustomCommand> parse(const QByteArray &json, const QString &file, QStringList *problems);
    // Where the user's files are: <data>/speech/commands.
    static QString folder(const QString &dataDirectory);
    // Every *.json in `folder`, by name. A missing folder is no problem.
    static std::vector<CustomCommand> load(const QString &folder, QStringList *problems);

    // The command whose phrase is the utterance: the words as written (case, punctuation and
    // Whisper's period ignored), placeholders taking one or more words; else a phrase without
    // placeholders that is close (a word misheard). The first fitting command wins. Only
    // commands of `language` (or of none); "auto" or empty: all. `plugins`: only the other
    // plugins' commands (true) or only the user's (false).
    static CustomMatch match(const QString &spoken, const std::vector<CustomCommand> &commands, const QString &language,
                             bool plugins);
    // `text` with each {name} replaced by its value; unknown names stay.
    static QString fillIn(QString text, const QMap<QString, QString> &values);
    // The placeholders of a phrase: "Ticket {nummer} {titel}" -> {"nummer", "titel"}.
    static QStringList placeholders(const QString &phrase);
};

} // namespace speech

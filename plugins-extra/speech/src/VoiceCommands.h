#pragma once

#include "CustomCommands.h"

#include <QMap>
#include <QString>
#include <QStringList>

#include <vector>

namespace speech {

// A command of w+'s menus as the plugin sees it (from PluginHost::commands()).
struct MenuCommand
{
    QString id;
    QString path; // in the UI language, e.g. "Datei › Speichern"
    bool enabled = true;
    bool checkable = false;
    bool checked = false;
};

// A control of the dialog in front (the API manager, the preferences), as the plugin sees it.
struct DialogControl
{
    enum class Type { Button, CheckBox, Tab, Field };
    Type type = Type::Button;
    QString text; // its label, e.g. "Neue API", "Zeilenumbruch", "Name"
    bool enabled = true;
    bool checked = false; // CheckBox
};

// What a spoken command asks for.
struct VoiceCommand
{
    enum class Kind {
        None,           // not understood
        StartDictation, // "Diktat starten"
        StopListening,  // "Befehle beenden"
        Find,           // "Suche nach dem Wort Error"
        Count,          // "Zähle das Wort Error"
        Heading,        // "Füge die Überschrift Offene Todos hinzu"
        Property,       // "Füge eine Property Count mit Getter und Setter ein"
        NewLine,        // "Neue Zeile"
        SelectWord,     // "Wort markieren": the word at the caret
        SelectLine,     // "Zeile markieren": the caret's line with its line ending
        Sequence,       // "Wort markieren, Ausschneiden, Neues Dokument, Einfügen": `steps` in order
        Run,            // a menu command by its name: "Speichern", "Zeilenumbruch an"
        Ambiguous,      // several menu commands fit; `candidates` names them
        AlreadyDone,    // a switch that is already in the wanted state
        Control,        // a control of the dialog in front: `control`, `state`
        DeleteLast,     // "Lösche den letzten Satz": `unit` (a TextUnit)
        Emphasis,       // "Schreibe schönes fett": `text`, `type` ("bold", "italic", "underline", "strike")
        Insert,         // the user's own command: insert `text` at the caret
        PluginCommand,  // another plugin's command: `commandId` of the plugin `control` with `values`
    };
    Kind kind = Kind::None;
    QString text;        // Find/Count/Heading: the text; Property: the name (as spoken words joined)
    bool wholeWord = false;
    int level = 1;       // Heading
    QString type;        // Property: "int", "string", "bool", "double" or a spoken type name
    bool getter = true;  // Property
    bool setter = true;
    QString commandId;   // Run
    QString commandPath; // Run, AlreadyDone
    QStringList candidates; // Ambiguous
    std::vector<VoiceCommand> steps; // Sequence
    int control = -1;    // Control: the index in the controls
    int state = -1;      // Control: -1 click/toggle/focus, 0/1 switch a check box off/on
    int unit = 0;        // DeleteLast: a TextUnit (Dictation.h)
    QMap<QString, QString> values; // PluginCommand: the words said for each {name}
};

// The command grammar: German and English phrases, pure functions.
class VoiceCommands
{
public:
    // A command, or several in a row ("A, B und dann C"): a sequence only when every part is
    // one, else the whole text is read as one command (a heading may have a comma).
    // `custom`: the user's own commands (they come first) and the other plugins' (after the
    // built-in phrases and exact menu names, before find/count/headings and close menu names);
    // `language` picks the user's commands that are only for one ("de", "en").
    static VoiceCommand parse(const QString &spoken, const std::vector<MenuCommand> &menu,
                              const std::vector<CustomCommand> &custom = {}, const QString &language = {});
    // Exactly one command.
    static VoiceCommand parseOne(const QString &spoken, const std::vector<MenuCommand> &menu,
                                 const std::vector<CustomCommand> &custom = {}, const QString &language = {});
    // What a matched own or plugin command does: Run (a command id or menu name), Sequence
    // (its steps parsed like spoken commands, without own commands), Insert or PluginCommand.
    // A step that is not understood is a None step with its words in `text`.
    static VoiceCommand fromCustom(const CustomMatch &match, const std::vector<MenuCommand> &menu);
    // 1.0 for equal texts, less the more letters differ (edit distance).
    static double similarity(const QString &a, const QString &b);
    // The prompt for Whisper in command mode: the usual command words, so a single short word
    // like "Kopieren" is heard as one (without it: "zu pieren", "probieren"). "de"/"en".
    static QString commandVocabulary(const QString &language);
    // The utterance without polite and filler words: "Kannst du bitte endlich den letzten Satz
    // löschen?" -> "den letzten Satz löschen". Commands are tried with it first.
    static QString withoutPoliteness(const QString &spoken);
    // Commands that edit the text, also in dictation: "Lösche den letzten Satz", "Streiche das
    // letzte Wort", "Schreibe schönes fett", "Unterstreiche schönes", "Streiche schönes durch".
    static VoiceCommand textEdit(const QString &spoken);
    static VoiceCommand textEditAsSaid(const QString &spoken);
    // A menu command by its name, its path, or a name close to it ("Speichern unter").
    static VoiceCommand findMenuCommand(const QString &name, const std::vector<MenuCommand> &menu);
    // "Setze Kodierung auf UTF-8", "Stelle Sprache auf Zeh Plus Plus", "Konvertiere nach UTF-8":
    // an entry of a submenu by its parent's and its own name.
    static VoiceCommand setTo(const QString &spoken, const std::vector<MenuCommand> &menu);
    // A control of the dialog in front: "OK", "Klicke auf Neue API", "Reiter Allgemein",
    // "Zeilenumbruch an", "Feld Name". Kind None when none fits.
    static VoiceCommand findControl(const QString &spoken, const std::vector<DialogControl> &controls);
    // A name as written or spoken, for comparing: "C++" and "Zeh plus plus" -> "c plus plus",
    // "C#" and "Zeh Scharp" -> "c sharp", "UTF-8" and "UTF acht" -> "utf 8".
    static QString spokenName(const QString &text);
};

// Text that the commands insert, by the language at the caret (EditorAccess::formatId).
class Snippets
{
public:
    // The heading's line: "## Offene Todos" (Markdown), "<h2>Offene Todos</h2>" (HTML), or the
    // text itself.
    static QString heading(const QString &formatId, const QString &text, int level);
    // A property with getter/setter in the language's usual form; lines separated by "\n",
    // without indentation. Empty when the language has none.
    static QString property(const QString &formatId, const QString &words, const QString &type, bool getter, bool setter);
    // `text` bold, italic, underlined or struck through in the language: Markdown "**x**",
    // HTML "<b>x</b>", LaTeX "\\textbf{x}"; empty where the language has none (plain text).
    static QString emphasis(const QString &formatId, const QString &style, const QString &text);
    // "max count" -> "MaxCount" / "maxCount" / "max_count".
    static QString pascalCase(const QString &words);
    static QString camelCase(const QString &words);
    static QString snakeCase(const QString &words);
};

} // namespace speech

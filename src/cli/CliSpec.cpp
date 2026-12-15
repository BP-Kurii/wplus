#include "CliSpec.h"

#include "wplus_version.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QSet>

namespace wplus::cli {

namespace {

using T = ParamType;

Param positional(const QString &name, ParamType type, const QString &help, bool required = true)
{
    return {name, type, true, help, required};
}

Param option(const QString &name, ParamType type, const QString &help)
{
    return {name, type, false, help, false};
}

// Where an edit or a selection applies (the same options for edit select/replace and doc read).
std::vector<Param> rangeOptions(bool withAll)
{
    std::vector<Param> params{
        option(QStringLiteral("lines"), T::String, QStringLiteral("Whole lines \"from-to\" or one line \"n\" (from 1).")),
        option(QStringLiteral("from"), T::String, QStringLiteral("Start \"line:column\" (from 1), with --to.")),
        option(QStringLiteral("to"), T::String, QStringLiteral("End \"line:column\" (exclusive), with --from.")),
        option(QStringLiteral("offset"), T::Integer, QStringLiteral("Start as a byte offset, with --length.")),
        option(QStringLiteral("length"), T::Integer, QStringLiteral("Length in bytes, with --offset.")),
    };
    if (withAll)
        params.push_back(option(QStringLiteral("all"), T::Flag, QStringLiteral("The whole document.")));
    return params;
}

std::vector<Command> makeCommands()
{
    std::vector<Command> list;
    const auto add = [&list](Command command) { list.push_back(std::move(command)); };

    // --- answered by the command line itself
    add({QStringLiteral("help"), Level::Read, QStringLiteral("The usage of all commands, or of one (\"wplus help doc read\")."), {},
         {positional(QStringLiteral("command"), T::String, QStringLiteral("A command, e.g. \"doc read\"."), false)}, false, true});
    add({QStringLiteral("commands"), Level::Read, QStringLiteral("All commands; with --json as a machine-readable schema."), {},
         {option(QStringLiteral("markdown"), T::Flag, QStringLiteral("CLI.md: the description of all commands."))}, false, true});
    add({QStringLiteral("version"), Level::Read, QStringLiteral("The version of w+."), {}, {}, false, true});

    // --- what the user sees
    add({QStringLiteral("context"), Level::Read,
         QStringLiteral("What the user is looking at: the active document, caret, selection and visible lines."),
         QStringLiteral("One call for \"what is open and where is the user\": the document's name, path, language and state, "
                        "the caret (line, column, offset), the selection with its text (up to 64 KiB), and the lines on screen."),
         {}, true});

    // --- documents
    add({QStringLiteral("doc.list"), Level::Read, QStringLiteral("The open tabs."),
         QStringLiteral("Index (from 0), name, path, language, size, modified, read-only and which one is active. "
                        "--doc takes an index, a path or a name from this list."),
         {}});
    add({QStringLiteral("doc.info"), Level::Read, QStringLiteral("Details of a document: path, size, lines, encoding, line ending, language."),
         {}, {}, true});
    add({QStringLiteral("doc.read"), Level::Read, QStringLiteral("The text of a document, or a part of it."),
         QStringLiteral("Without a range the whole document (at most 4 MiB; larger ones need a range). Unsaved changes are "
                        "included. Passwords and words hidden by the BadWord filter come masked unless masking is switched off."),
         rangeOptions(false), true});
    add({QStringLiteral("doc.open"), Level::Change, QStringLiteral("Opens a file (or switches to it), optionally at a line."),
         {},
         {positional(QStringLiteral("path"), T::String, QStringLiteral("The file; relative to the current folder.")),
          option(QStringLiteral("line"), T::Integer, QStringLiteral("Puts the caret on this line (from 1).")),
          option(QStringLiteral("column"), T::Integer, QStringLiteral("And this column (from 1).")),
          option(QStringLiteral("readonly"), T::Flag, QStringLiteral("Opens it write-protected.")),
          option(QStringLiteral("language"), T::String, QStringLiteral("Treats it as this language (see \"view languages\")."))}});
    add({QStringLiteral("doc.new"), Level::Change, QStringLiteral("A new document, optionally with text."), {},
         {option(QStringLiteral("text"), T::Text, QStringLiteral("Its text (\"-\": standard input).")),
          option(QStringLiteral("language"), T::String, QStringLiteral("Its language (see \"view languages\")."))}});
    add({QStringLiteral("doc.activate"), Level::Change, QStringLiteral("Switches to a tab (given with --doc)."), {}, {}, true});
    add({QStringLiteral("doc.save"), Level::Change, QStringLiteral("Saves a document."),
         QStringLiteral("--as saves under a new name; w+ asks the user first if that file exists."),
         {option(QStringLiteral("as"), T::String, QStringLiteral("A new file name."))}, true});
    add({QStringLiteral("doc.close"), Level::Change, QStringLiteral("Closes a tab."),
         QStringLiteral("A document with unsaved changes is only closed after the user agrees in w+."), {}, true});

    // --- editing
    add({QStringLiteral("edit.caret"), Level::Change, QStringLiteral("The caret: shown without options, moved with them."), {},
         {option(QStringLiteral("line"), T::Integer, QStringLiteral("Line (from 1).")),
          option(QStringLiteral("column"), T::Integer, QStringLiteral("Column (from 1, characters).")),
          option(QStringLiteral("offset"), T::Integer, QStringLiteral("A byte offset instead of line and column."))},
         true});
    {
        std::vector<Param> params = rangeOptions(true);
        add({QStringLiteral("edit.select"), Level::Change, QStringLiteral("Selects a range."), {}, params, true});
    }
    add({QStringLiteral("edit.selection"), Level::Read, QStringLiteral("The selected text and where it is."), {}, {}, true});
    add({QStringLiteral("edit.insert"), Level::Change, QStringLiteral("Types text at the caret (replacing the selection)."),
         QStringLiteral("Line breaks follow the document's style. Placeholders of masked passwords («WPLUS_SECRET_n») "
                        "are put back to their values."),
         {positional(QStringLiteral("text"), T::Text, QStringLiteral("The text (\"-\": standard input)."))}, true});
    {
        std::vector<Param> params{positional(QStringLiteral("text"), T::Text, QStringLiteral("The new text (\"-\": standard input)."))};
        const std::vector<Param> range = rangeOptions(true);
        params.insert(params.end(), range.begin(), range.end());
        add({QStringLiteral("edit.replace"), Level::Change, QStringLiteral("Replaces a range (default: the selection) with text."),
             QStringLiteral("One undo step. An empty text deletes the range. Do not send back text that came masked with "
                            "'*' (BadWord): it would replace the real words."),
             params, true});
    }
    for (const auto &[id, summary] : std::vector<std::pair<const char *, const char *>>{
             {"edit.copy", "Copies the selection to the clipboard."},
             {"edit.cut", "Cuts the selection to the clipboard."},
             {"edit.paste", "Pastes the clipboard at the caret."},
             {"edit.undo", "Undoes the last change."},
             {"edit.redo", "Redoes the last undone change."}})
        add({QLatin1String(id), Level::Change, QLatin1String(summary), {}, {}, true});
    add({QStringLiteral("edit.scroll"), Level::Change, QStringLiteral("Scrolls the view."), {},
         {option(QStringLiteral("line"), T::Integer, QStringLiteral("This line at the top (from 1).")),
          option(QStringLiteral("by"), T::Integer, QStringLiteral("By this many lines (negative: up).")),
          option(QStringLiteral("caret"), T::Flag, QStringLiteral("To the caret."))},
         true});

    // --- views
    add({QStringLiteral("view.mode"), Level::Change, QStringLiteral("Text, reading, hex or graphic view."),
         QStringLiteral("text, reading (rendered, not editable; a click follows links), hex, split (text and hex side by side), "
                        "graphic (the picture alone), beside (the picture next to the text or hex view), nographic."),
         {positional(QStringLiteral("mode"), T::String,
                     QStringLiteral("text | reading | hex | split | graphic | beside | nographic"))},
         true});
    add({QStringLiteral("view.language"), Level::Change, QStringLiteral("The language of a document: shown without a value, set with one."),
         QStringLiteral("\"auto\" detects it again, \"text\" is plain text."),
         {positional(QStringLiteral("language"), T::String, QStringLiteral("A language id (see \"view languages\"), auto or text."), false)},
         true});
    add({QStringLiteral("view.languages"), Level::Read, QStringLiteral("The languages w+ knows (id and name)."), {}, {}});
    add({QStringLiteral("view.zoom"), Level::Change, QStringLiteral("The zoom of a document's view: shown without a value."), {},
         {positional(QStringLiteral("percent"), T::Integer, QStringLiteral("40 to 400."), false)}, true});

    // --- menu commands
    add({QStringLiteral("run"), Level::Change, QStringLiteral("Runs a menu command by its id (\"run --list\" lists them)."),
         QStringLiteral("Every command of the menus has an id (the same as for keyboard shortcuts), e.g. \"wrapWindowWidth\", "
                        "\"toggleWhitespace\", \"format:json\". Commands that open dialogs wait for the user."),
         {positional(QStringLiteral("command"), T::String, QStringLiteral("The command's id."), false),
          option(QStringLiteral("list"), T::Flag, QStringLiteral("Lists the commands with id, menu path and state."))}});

    // --- settings, profiles, restore points
    const QString temporaryHelp = QStringLiteral("Only until w+ ends (or \"settings revert\"): the restore point \"temporary\" is "
                                                 "made first and applied again then.");
    add({QStringLiteral("settings.get"), Level::Read, QStringLiteral("Shows settings: all, one key, or the keys starting with a prefix."),
         QStringLiteral("Keys as in the settings file, e.g. \"editor/tabWidth\", \"view/wrapMode\", \"graphic/minimap\". Some keys are "
                        "read-only from outside (remote control, where secrets are kept); secrets are never settings."),
         {positional(QStringLiteral("key"), T::String, QStringLiteral("A key, or the start of keys (\"editor\", \"graphic/\")."), false),
          option(QStringLiteral("defaults"), T::Flag, QStringLiteral("Also each value's default and access (full, read-only)."))}});
    add({QStringLiteral("settings.set"), Level::Change, QStringLiteral("Changes a setting, permanently or for this session."),
         QStringLiteral("The value is read as the setting's type: true/false (on/off), numbers, text, a JSON array for lists. "
                        "Values out of range are corrected like in the settings file; the answer shows the value now."),
         {positional(QStringLiteral("key"), T::String, QStringLiteral("The key (see \"settings get\").")),
          positional(QStringLiteral("value"), T::Text, QStringLiteral("The new value (\"-\": standard input).")),
          option(QStringLiteral("temporary"), T::Flag, temporaryHelp)}});
    add({QStringLiteral("settings.reset"), Level::Change, QStringLiteral("Sets settings back to their defaults."),
         QStringLiteral("A key ending in '/' resets every changeable key below it (\"graphic/\")."),
         {positional(QStringLiteral("key"), T::String, QStringLiteral("A key or a prefix ending in '/'.")),
          option(QStringLiteral("temporary"), T::Flag, temporaryHelp)}});
    add({QStringLiteral("settings.revert"), Level::Change, QStringLiteral("Undoes the temporary changes now."), {}, {}});
    add({QStringLiteral("settings.keep"), Level::Change, QStringLiteral("Keeps the temporary changes: they stay after w+ ends."), {}, {}});
    add({QStringLiteral("profile.list"), Level::Read, QStringLiteral("The saved settings profiles."), {}, {}});
    add({QStringLiteral("profile.show"), Level::Read, QStringLiteral("The settings of a profile."), {},
         {positional(QStringLiteral("name"), T::String, QStringLiteral("The profile."))}});
    add({QStringLiteral("profile.save"), Level::Change, QStringLiteral("Saves the current settings as a profile."),
         QStringLiteral("Profiles are JSON files in w+'s data folder (profiles/); read-only keys are left out."),
         {positional(QStringLiteral("name"), T::String, QStringLiteral("Letters, digits, space, '.', '_', '-'.")),
          option(QStringLiteral("only"), T::String, QStringLiteral("Only keys starting with these prefixes, comma-separated (\"editor,view\").")),
          option(QStringLiteral("overwrite"), T::Flag, QStringLiteral("Replaces a profile of that name."))}});
    add({QStringLiteral("profile.load"), Level::Change, QStringLiteral("Applies a profile's settings (the others stay)."), {},
         {positional(QStringLiteral("name"), T::String, QStringLiteral("The profile.")),
          option(QStringLiteral("temporary"), T::Flag, temporaryHelp)}});
    add({QStringLiteral("profile.delete"), Level::Danger, QStringLiteral("Deletes a profile (w+ asks the user first)."), {},
         {positional(QStringLiteral("name"), T::String, QStringLiteral("The profile."))}});
    add({QStringLiteral("restore.list"), Level::Read, QStringLiteral("The restore points of the settings, newest first."), {}, {}});
    add({QStringLiteral("restore.create"), Level::Change, QStringLiteral("Remembers the current settings as a restore point."),
         QStringLiteral("Without a name: the date and time."),
         {positional(QStringLiteral("name"), T::String, QStringLiteral("Letters, digits, space, '.', '_', '-'."), false),
          option(QStringLiteral("overwrite"), T::Flag, QStringLiteral("Replaces a point of that name."))}});
    add({QStringLiteral("restore.apply"), Level::Change, QStringLiteral("Sets the settings back to a restore point."),
         QStringLiteral("Every changeable setting gets the point's value. The point stays (\"temporary\" goes)."),
         {positional(QStringLiteral("name"), T::String, QStringLiteral("The restore point."))}});
    add({QStringLiteral("restore.delete"), Level::Danger, QStringLiteral("Deletes a restore point (w+ asks the user first)."), {},
         {positional(QStringLiteral("name"), T::String, QStringLiteral("The restore point."))}});

    // --- errors and spelling
    add({QStringLiteral("issues.syntax"), Level::Read, QStringLiteral("The syntax errors and warnings of a document (View > Syntax Errors)."),
         QStringLiteral("Waits for the structure analysis. Hints (e.g. unknown variables) only with --hints."),
         {option(QStringLiteral("hints"), T::Flag, QStringLiteral("Hints too.")),
          option(QStringLiteral("max"), T::Integer, QStringLiteral("At most so many (default 1000)."))},
         true});
    add({QStringLiteral("issues.spelling"), Level::Read, QStringLiteral("The spelling and grammar mistakes of a document (View > Spelling and Grammar Errors)."),
         QStringLiteral("The same words and rules as the wavy lines; waits until the words are checked (at most 30 s). "
                        "Each entry has suggestions."),
         {option(QStringLiteral("max"), T::Integer, QStringLiteral("At most so many (default 1000).")),
          option(QStringLiteral("max-bytes"), T::Integer, QStringLiteral("Only the first bytes of the document (default 16 MiB)."))},
         true});
    add({QStringLiteral("spell.check"), Level::Read, QStringLiteral("Checks words: the wrong ones with suggestions."),
         QStringLiteral("In the languages chosen in the preferences, or in one with --language (any installed dictionary)."),
         {positional(QStringLiteral("text"), T::Text, QStringLiteral("The text (\"-\": standard input).")),
          option(QStringLiteral("language"), T::String, QStringLiteral("A dictionary, e.g. \"de\" or \"en-GB\"."))}});

    // --- search
    const std::vector<Param> query{
        option(QStringLiteral("mode"), T::String, QStringLiteral("normal (default), extended (\\n \\t \\0 ...) or regex.")),
        option(QStringLiteral("case"), T::Flag, QStringLiteral("Match case.")),
        option(QStringLiteral("word"), T::Flag, QStringLiteral("Whole words only.")),
    };
    {
        std::vector<Param> params{positional(QStringLiteral("pattern"), T::Text, QStringLiteral("What to find."))};
        params.insert(params.end(), query.begin(), query.end());
        params.push_back(option(QStringLiteral("max"), T::Integer, QStringLiteral("At most so many matches (default 1000).")));
        add({QStringLiteral("search.find"), Level::Read, QStringLiteral("Finds text in a document (its current text, also unsaved)."), {},
             params, true});
        std::vector<Param> files = params;
        files.push_back(option(QStringLiteral("folder"), T::String, QStringLiteral("The folder (default: the current one).")));
        files.push_back(option(QStringLiteral("filter"), T::String, QStringLiteral("File names, e.g. \"*.txt;*.json\" (default all).")));
        files.push_back(option(QStringLiteral("no-subfolders"), T::Flag, QStringLiteral("Only the folder itself.")));
        add({QStringLiteral("search.files"), Level::Read, QStringLiteral("Find in Files: a folder and its subfolders."),
             QStringLiteral("Open documents are searched as they are in w+ (with unsaved changes); binary files are skipped."),
             files});
        std::vector<Param> replace{positional(QStringLiteral("pattern"), T::Text, QStringLiteral("What to find.")),
                                   positional(QStringLiteral("with"), T::Text, QStringLiteral("The replacement (regex: \\1 ... for groups)."), false)};
        replace.insert(replace.end(), query.begin(), query.end());
        add({QStringLiteral("search.replace"), Level::Change, QStringLiteral("Replaces every match in a document (one undo step)."), {},
             replace, true});
    }

    // --- comparisons
    const Param compareTab = option(QStringLiteral("compare"), T::Integer, QStringLiteral("The comparison's tab (default: the active one, else the only one)."));
    add({QStringLiteral("compare.open"), Level::Change, QStringLiteral("Compares two files in a compare tab (open documents as they are)."), {},
         {positional(QStringLiteral("left"), T::String, QStringLiteral("The left file.")),
          positional(QStringLiteral("right"), T::String, QStringLiteral("The right file."))}});
    add({QStringLiteral("compare.diff"), Level::Read, QStringLiteral("The differences of a comparison: blocks with their lines on each side."),
         QStringLiteral("Lines count from 1. Kinds: changed, deleted (only left), inserted (only right). Byte comparisons and "
                        "pictures have no line blocks."),
         {compareTab, option(QStringLiteral("text"), T::Flag, QStringLiteral("With the lines of each side (at most 200 per block)."))}});
    add({QStringLiteral("compare.next"), Level::Change, QStringLiteral("Goes to the next difference."), {}, {compareTab}});
    add({QStringLiteral("compare.prev"), Level::Change, QStringLiteral("Goes to the previous difference."), {}, {compareTab}});
    add({QStringLiteral("compare.copy"), Level::Change, QStringLiteral("Copies the current difference (or everything) to the other side."),
         QStringLiteral("Like Ctrl+Left/Right in the Parallel menu; one undo step."),
         {option(QStringLiteral("to"), T::String, QStringLiteral("\"right\" or \"left\".")),
          option(QStringLiteral("all"), T::Flag, QStringLiteral("The whole text.")), compareTab}});

    // --- bytes and reverse engineering
    add({QStringLiteral("bytes.read"), Level::Read, QStringLiteral("Bytes of a document as hex (default: the first 256)."), {},
         {option(QStringLiteral("offset"), T::Integer, QStringLiteral("Where to start (default 0).")),
          option(QStringLiteral("length"), T::Integer, QStringLiteral("How many (default 256, at most 1 MiB).")),
          option(QStringLiteral("dump"), T::Flag, QStringLiteral("As a hex dump with offsets and text instead of one hex string."))},
         true});
    add({QStringLiteral("bytes.write"), Level::Change, QStringLiteral("Overwrites bytes of a document (one undo step)."),
         QStringLiteral("The bytes replace as many bytes at the offset; past the end they are appended."),
         {positional(QStringLiteral("hex"), T::Text, QStringLiteral("The bytes as hex, e.g. \"90 90 C3\".")),
          option(QStringLiteral("offset"), T::Integer, QStringLiteral("Where (required)."))},
         true});
    add({QStringLiteral("re.map"), Level::Read, QStringLiteral("A program's sections: addresses, file offsets, entry point (PE, ELF, Mach-O)."), {}, {}, true});
    add({QStringLiteral("re.strings"), Level::Read, QStringLiteral("The readable strings of a document (View > Strings)."), {},
         {option(QStringLiteral("min"), T::Integer, QStringLiteral("Characters at least (default 4).")),
          option(QStringLiteral("max"), T::Integer, QStringLiteral("At most so many (default 1000).")),
          option(QStringLiteral("no-utf16"), T::Flag, QStringLiteral("ASCII only.")),
          option(QStringLiteral("contains"), T::String, QStringLiteral("Only strings containing this (case ignored)."))},
         true});
    add({QStringLiteral("re.entropy"), Level::Read, QStringLiteral("The entropy of a document in blocks (bits per byte, 0-8)."), {},
         {option(QStringLiteral("blocks"), T::Integer, QStringLiteral("How many blocks (default 64)."))}, true});
    add({QStringLiteral("re.disasm"), Level::Read, QStringLiteral("x86/x64 instructions (Intel syntax) from an offset or address."),
         QStringLiteral("Programs give the mode and addresses; other files are read as 64-bit code at address 0 unless --bits says otherwise."),
         {option(QStringLiteral("offset"), T::Integer, QStringLiteral("File offset (default: the entry point, else 0).")),
          option(QStringLiteral("address"), T::String, QStringLiteral("A virtual address instead (hex).")),
          option(QStringLiteral("count"), T::Integer, QStringLiteral("Instructions (default 32, at most 5000).")),
          option(QStringLiteral("bits"), T::Integer, QStringLiteral("16, 32 or 64."))},
         true});
    add({QStringLiteral("re.yara"), Level::Read, QStringLiteral("Runs YARA rules over a document (w+'s own YARA subset)."), {},
         {positional(QStringLiteral("rules"), T::String, QStringLiteral("The rules file."))}, true});
    add({QStringLiteral("re.patches"), Level::Read, QStringLiteral("The changed bytes against the file on disk (View > Patches)."), {},
         {option(QStringLiteral("dif"), T::Flag, QStringLiteral("As an IDA .dif text."))}, true});
    add({QStringLiteral("re.structure"), Level::Read, QStringLiteral("The binary format's parts of a document (sections and fields)."),
         QStringLiteral("What the hex view and the data inspector show, with applied structures and templates; waits for the analysis."),
         {option(QStringLiteral("max"), T::Integer, QStringLiteral("At most so many parts (default 2000).")),
          option(QStringLiteral("offset"), T::Integer, QStringLiteral("Only the parts around this offset."))},
         true});
    add({QStringLiteral("re.template"), Level::Read, QStringLiteral("Runs a C structure or 010 template (.bt) over a document."),
         QStringLiteral("Read-only; with --apply the hex view shows it as a layer (View > Apply Structure / Template)."),
         {positional(QStringLiteral("file"), T::String, QStringLiteral("The structure or template file.")),
          option(QStringLiteral("type"), T::String, QStringLiteral("One type of it at the offset (default: the whole template).")),
          option(QStringLiteral("offset"), T::Integer, QStringLiteral("Where it starts (default 0).")),
          option(QStringLiteral("big-endian"), T::Flag, QStringLiteral("Big endian.")),
          option(QStringLiteral("max"), T::Integer, QStringLiteral("At most so many parts in the answer (default 2000).")),
          option(QStringLiteral("apply"), T::Flag, QStringLiteral("Also show it in the hex view."))},
         true});

    // --- the structure: what View > Outline shows and the find dialog's Structure path
    add({QStringLiteral("doc.outline"), Level::Read, QStringLiteral("The outline of a document: keys, sections, headings, functions with their lines."),
         QStringLiteral("As View > Outline builds it (structured formats and programming languages); waits for the analysis."),
         {option(QStringLiteral("max"), T::Integer, QStringLiteral("At most so many entries (default 2000)."))}, true});
    add({QStringLiteral("doc.query"), Level::Read, QStringLiteral("JSONPath or XPath on a document: the matching nodes with their lines."),
         QStringLiteral("JSONPath for JSON/YAML/TOML (\"$.users[*].name\", filters \"[?(@.age > 30)]\"), XPath for XML/HTML "
                        "(\"//item[@id='3']/name\"); the same subsets as the find dialog's Structure path."),
         {positional(QStringLiteral("path"), T::Text, QStringLiteral("The JSONPath or XPath.")),
          option(QStringLiteral("max"), T::Integer, QStringLiteral("At most so many matches (default 1000)."))},
         true});

    // --- working with the user
    {
        std::vector<Param> params{positional(QStringLiteral("text"), T::Text, QStringLiteral("The proposed text (\"-\": standard input)."))};
        const std::vector<Param> where = rangeOptions(true);
        params.insert(params.end(), where.begin(), where.end());
        params.push_back(option(QStringLiteral("title"), T::String, QStringLiteral("The comparison's title (default \"Proposal\").")));
        params.push_back(option(QStringLiteral("wait"), T::Flag, QStringLiteral("Wait until the user took or discarded it (up to --timeout).")));
        add({QStringLiteral("propose"), Level::Change, QStringLiteral("Proposes a change: a comparison the user takes or discards."),
             QStringLiteral("Replaces a range (default: the selection, else the whole document) in a working copy shown beside "
                            "the document; nothing changes until the user takes it (Take All). With --wait the answer says which."),
             params, true});
    }
    {
        std::vector<Param> params = rangeOptions(false);
        params.push_back(option(QStringLiteral("note"), T::Text, QStringLiteral("A note shown beside it.")));
        params.push_back(option(QStringLiteral("clear"), T::Flag, QStringLiteral("Removes the pointer.")));
        add({QStringLiteral("point"), Level::Change, QStringLiteral("Points the user at a range: framed, with a note, scrolled into view."),
             QStringLiteral("Does not change the text, the selection or the user's highlights. It goes with Escape, an edit inside "
                            "it, the next point or --clear. Without a range: the caret."),
             params, true});
    }
    add({QStringLiteral("screenshot"), Level::Read, QStringLiteral("A picture (PNG) of the window or of a document's view."),
         QStringLiteral("Refused while a password or secret would be in the picture (when masking is on, as for text)."),
         {option(QStringLiteral("file"), T::String, QStringLiteral("Where to write the PNG (with --json without it: base64 in the answer).")),
          option(QStringLiteral("view"), T::Flag, QStringLiteral("Only the document's view, not the whole window."))},
         true});
    add({QStringLiteral("wait"), Level::Read, QStringLiteral("Waits until w+ is idle: documents indexed, analyses and checks done."),
         QStringLiteral("Useful after opening files or editing, before reading errors or structure."),
         {option(QStringLiteral("idle"), T::Flag, QStringLiteral("Until nothing runs in the background (the default).")),
          option(QStringLiteral("seconds"), T::Integer, QStringLiteral("At most so long (default 60)."))}});
    {
        Command watch{QStringLiteral("watch"), Level::Read, QStringLiteral("Prints what happens in w+ as it happens (one line per event)."),
                      QStringLiteral("Events: opened, closed, activated, edited, saved, modified, caret, selection, settings. "
                                     "Ends after --count events, --seconds, or Ctrl+C."),
                      {option(QStringLiteral("events"), T::String, QStringLiteral("Only these, comma-separated (default all but caret and selection).")),
                       option(QStringLiteral("count"), T::Integer, QStringLiteral("Stop after so many events.")),
                       option(QStringLiteral("seconds"), T::Integer, QStringLiteral("Stop after so long."))}};
        watch.streams = true;
        add(watch);
    }
    add({QStringLiteral("quit"), Level::Danger, QStringLiteral("Ends w+."),
         QStringLiteral("The window asks about unsaved changes as when closing it; a headless w+ (--headless) ends at once "
                        "and drops unsaved changes."),
         {}});

    // --- answered by the command line, talking to w+
    add({QStringLiteral("mcp"), Level::Read, QStringLiteral("An MCP server on standard input/output: every command as a tool."),
         QStringLiteral("For AI agents (Claude Code: \"claude mcp add wplus -- wplus mcp\"). Each tool call is one command "
                        "with the same rules (masking, questions to the user). With --headless the tools use the headless w+."),
         {option(QStringLiteral("tools"), T::String,
                 QStringLiteral("Only these tools, comma-separated; \"*\" at the end matches the rest (\"re_*,doc_query\")."))},
         false, true});
    add({QStringLiteral("batch"), Level::Change, QStringLiteral("Runs the command lines of a file, one per line."),
         QStringLiteral("Lines as on the command line without \"wplus\" (quotes as in a shell); empty lines and lines starting "
                        "with # are skipped. Stops at the first failure unless --keep-going; the exit code is the first failure's."),
         {positional(QStringLiteral("file"), T::String, QStringLiteral("The file (\"-\": standard input).")),
          option(QStringLiteral("keep-going"), T::Flag, QStringLiteral("Go on after a failure."))},
         false, true});

    // --- plugins (PluginHost::addCliCommand, API 1.52)
    add({QStringLiteral("plugin.list"), Level::Read, QStringLiteral("The commands of the active plugins."), {}, {}});
    add({QStringLiteral("plugin.run"), Level::Change, QStringLiteral("Runs a plugin's command."),
         QStringLiteral("What the input means is up to the command (see \"wplus plugin list\")."),
         {positional(QStringLiteral("name"), T::String, QStringLiteral("The command, e.g. \"checksum\".")),
          positional(QStringLiteral("input"), T::Text, QStringLiteral("Its input (\"-\": standard input)."), false)}});
    return list;
}

QString typeName(ParamType type)
{
    switch (type) {
    case ParamType::String:
        return QStringLiteral("string");
    case ParamType::Integer:
        return QStringLiteral("integer");
    case ParamType::Flag:
        return QStringLiteral("flag");
    case ParamType::Text:
        return QStringLiteral("text");
    }
    return {};
}

QString usageLine(const Command &command)
{
    QString line = QStringLiteral("wplus ") + command.words();
    for (const Param &param : command.params) {
        QString part;
        if (param.positional)
            part = QLatin1Char('<') + param.name + QLatin1Char('>');
        else if (param.type == ParamType::Flag)
            part = QStringLiteral("--") + param.name;
        else
            part = QStringLiteral("--") + param.name + QStringLiteral(" <") + typeName(param.type) + QLatin1Char('>');
        line += QLatin1Char(' ') + (param.required ? part : QLatin1Char('[') + part + QLatin1Char(']'));
    }
    if (command.targetsDocument)
        line += QStringLiteral(" [--doc <tab>]");
    return line;
}

const QString kGlobalOptions = QStringLiteral(
    "  --json          The answer as JSON ({\"ok\": true, \"result\": ...} or {\"ok\": false, \"error\": ...}).\n"
    "  --doc <tab>     The document: an index from \"doc list\", a path or a file name (default: the active tab).\n"
    "  --no-start      Fail instead of starting w+ when it does not run.\n"
    "  --timeout <s>   How long to wait for w+ (default 120 seconds).\n"
    "  --headless      Talk to the headless w+ (invisible, its own; started when needed, ends 15 minutes after\n"
    "                  its last command or with \"wplus quit --headless\").\n");

const QString kStartOptions = QStringLiteral(
    "  wplus [files...]           Opens files in the running w+ (or starts it). \"file:line[:column]\" goes there.\n"
    "  --new-window               A w+ of its own, not the running one.\n"
    "  --readonly                 Opens the files write-protected.\n"
    "  --offline                  This session never goes to the Internet by itself (when it opens the window).\n"
    "  --headless                 A w+ without a window for scripts: no session, no questions (see --headless above).\n"
    "  -v, --version              Prints the version.\n"
    "  -h, --help                 Prints this help.\n");

} // namespace

const std::vector<Command> &commands()
{
    static const std::vector<Command> list = makeCommands();
    return list;
}

const Command *find(const QString &id)
{
    for (const Command &command : commands())
        if (command.id == id)
            return &command;
    return nullptr;
}

QString levelName(Level level)
{
    switch (level) {
    case Level::Read:
        return QStringLiteral("read");
    case Level::Change:
        return QStringLiteral("change");
    case Level::Danger:
        return QStringLiteral("danger");
    }
    return {};
}

bool isCommandLine(const QStringList &arguments)
{
    // Global options may come first ("wplus --headless doc list"); alone they start the window.
    int index = 0;
    while (index < arguments.size()) {
        const QString &argument = arguments[index];
        if (argument == QLatin1String("--json") || argument == QLatin1String("--no-start") || argument == QLatin1String("--headless")
            || argument.startsWith(QLatin1String("--timeout="))) {
            ++index;
        } else if (argument == QLatin1String("--timeout")) {
            index += 2;
        } else {
            break;
        }
    }
    if (index >= arguments.size())
        return false;
    const QString &first = arguments[index];
    static const QSet<QString> options{QStringLiteral("-v"), QStringLiteral("--version"), QStringLiteral("-h"), QStringLiteral("--help")};
    if (options.contains(first))
        return true;
    for (const Command &command : commands())
        if (command.id.section(QLatin1Char('.'), 0, 0) == first)
            return true;
    return false;
}

Parsed parse(const QStringList &arguments, const std::function<QString()> &readStandardInput)
{
    Parsed parsed;
    QStringList words;
    QStringList rest;
    // Global options first (anywhere on the line).
    for (int i = 0; i < arguments.size(); ++i) {
        const QString &argument = arguments[i];
        if (argument == QLatin1String("--json")) {
            parsed.json = true;
        } else if (argument == QLatin1String("--no-start")) {
            parsed.noStart = true;
        } else if (argument == QLatin1String("--headless")) {
            parsed.headless = true;
        } else if (argument == QLatin1String("--timeout") || argument.startsWith(QLatin1String("--timeout="))) {
            const QString value = argument.contains(QLatin1Char('=')) ? argument.section(QLatin1Char('='), 1)
                                                                       : (i + 1 < arguments.size() ? arguments[++i] : QString());
            bool ok = false;
            const int seconds = value.toInt(&ok);
            if (!ok || seconds <= 0) {
                parsed.error = QStringLiteral("--timeout needs a number of seconds.");
                return parsed;
            }
            parsed.timeoutMs = seconds * 1000;
        } else {
            rest << argument;
        }
    }
    if (rest.isEmpty() || rest.first() == QLatin1String("-h") || rest.first() == QLatin1String("--help")) {
        parsed.command = find(QStringLiteral("help"));
        return parsed;
    }
    if (rest.first() == QLatin1String("-v") || rest.first() == QLatin1String("--version")) {
        parsed.command = find(QStringLiteral("version"));
        return parsed;
    }
    // The longest command whose words start the line ("doc read" before "doc").
    int used = 0;
    if (rest.size() >= 2)
        parsed.command = find(rest[0] + QLatin1Char('.') + rest[1]);
    if (parsed.command) {
        used = 2;
    } else {
        parsed.command = find(rest[0]);
        used = 1;
    }
    if (!parsed.command) {
        parsed.error = QStringLiteral("Unknown command \"%1\". See \"wplus help\".").arg(rest.mid(0, 2).join(QLatin1Char(' ')));
        return parsed;
    }
    rest = rest.mid(used);
    const Command &command = *parsed.command;
    if (command.id == QLatin1String("help")) {
        parsed.helpTopic = rest.join(QLatin1Char(' '));
        return parsed;
    }
    std::vector<const Param *> positionals;
    for (const Param &param : command.params)
        if (param.positional)
            positionals.push_back(&param);
    size_t nextPositional = 0;
    const auto setValue = [&](const Param &param, const QString &value) -> bool {
        switch (param.type) {
        case ParamType::Integer: {
            bool ok = false;
            // Hexadecimal with 0x (offsets of binary files), else decimal.
            const bool hex = value.startsWith(QLatin1String("0x"), Qt::CaseInsensitive);
            const qlonglong number = hex ? value.mid(2).toLongLong(&ok, 16) : value.toLongLong(&ok);
            if (!ok) {
                parsed.error = QStringLiteral("%1 needs a number, not \"%2\".").arg(param.name, value);
                return false;
            }
            parsed.args.insert(param.name, number);
            return true;
        }
        case ParamType::Text:
            parsed.args.insert(param.name, value == QLatin1String("-") && readStandardInput ? readStandardInput() : value);
            return true;
        case ParamType::String:
        case ParamType::Flag:
            parsed.args.insert(param.name, value);
            return true;
        }
        return true;
    };
    for (int i = 0; i < rest.size(); ++i) {
        const QString &argument = rest[i];
        if (argument.startsWith(QLatin1String("--")) && argument.size() > 2) {
            QString name = argument.mid(2);
            QString value;
            bool hasValue = false;
            if (const qsizetype equals = name.indexOf(QLatin1Char('=')); equals > 0) {
                value = name.mid(equals + 1);
                name = name.left(equals);
                hasValue = true;
            }
            if (name == QLatin1String("doc") && command.targetsDocument) {
                if (!hasValue) {
                    if (i + 1 >= rest.size()) {
                        parsed.error = QStringLiteral("--doc needs a tab: an index, a path or a name.");
                        return parsed;
                    }
                    value = rest[++i];
                }
                parsed.args.insert(QStringLiteral("doc"), value);
                continue;
            }
            const Param *param = nullptr;
            for (const Param &candidate : command.params)
                if (!candidate.positional && candidate.name == name)
                    param = &candidate;
            if (!param) {
                parsed.error = QStringLiteral("\"wplus %1\" has no option --%2. See \"wplus help %1\".").arg(command.words(), name);
                return parsed;
            }
            if (param->type == ParamType::Flag) {
                parsed.args.insert(param->name, true);
                continue;
            }
            if (!hasValue) {
                if (i + 1 >= rest.size()) {
                    parsed.error = QStringLiteral("--%1 needs a value.").arg(name);
                    return parsed;
                }
                value = rest[++i];
            }
            if (!setValue(*param, value))
                return parsed;
            continue;
        }
        if (nextPositional >= positionals.size()) {
            parsed.error = QStringLiteral("Too many values for \"wplus %1\": \"%2\". See \"wplus help %1\".").arg(command.words(), argument);
            return parsed;
        }
        if (!setValue(*positionals[nextPositional++], argument))
            return parsed;
    }
    for (const Param *param : positionals) {
        if (param->required && !parsed.args.contains(param->name)) {
            parsed.error = QStringLiteral("\"wplus %1\" needs <%2>. See \"wplus help %1\".").arg(command.words(), param->name);
            return parsed;
        }
    }
    return parsed;
}

QString helpText(const QString &topic)
{
    if (!topic.isEmpty()) {
        const Command *command = find(QString(topic).replace(QLatin1Char(' '), QLatin1Char('.')));
        if (!command)
            return QStringLiteral("Unknown command \"%1\". See \"wplus help\".\n").arg(topic);
        QString text = QStringLiteral("Usage: ") + usageLine(*command) + QStringLiteral("\n\n") + command->summary + QLatin1Char('\n');
        if (!command->details.isEmpty())
            text += QLatin1Char('\n') + command->details + QLatin1Char('\n');
        if (!command->params.empty()) {
            text += QStringLiteral("\nOptions:\n");
            for (const Param &param : command->params) {
                const QString name = param.positional ? QLatin1Char('<') + param.name + QLatin1Char('>') : QStringLiteral("--") + param.name;
                text += QStringLiteral("  %1 %2\n").arg(name, -16).arg(param.help);
            }
        }
        if (!command->local)
            text += QStringLiteral("\nLevel: %1\n").arg(levelName(command->level));
        return text;
    }
    QString text = QStringLiteral("w+ %1 - command line\n\n"
                                  "Usage: wplus <command> [options]   (commands go to the running w+ and wait for its answer)\n\n"
                                  "Commands:\n")
                       .arg(QStringLiteral(WPLUS_VERSION_FULL));
    for (const Command &command : commands())
        text += QStringLiteral("  %1 %2\n").arg(command.words(), -16).arg(command.summary);
    text += QStringLiteral("\nOptions for every command:\n") + kGlobalOptions;
    text += QStringLiteral("\nStarting w+:\n") + kStartOptions;
    text += QStringLiteral("\n\"wplus help <command>\" describes one command; CLI.md describes them all.\n");
    return text;
}

namespace {

QString toolName(const Command &command)
{
    return QString(command.id).replace(QLatin1Char('.'), QLatin1Char('_'));
}

bool isMcpTool(const Command &command, const QStringList &only)
{
    // Not the command line's own, not streams (watch), and never "quit": an agent ends no editor.
    if (command.local || command.streams || command.id == QLatin1String("quit"))
        return false;
    if (only.isEmpty())
        return true;
    const QString name = toolName(command);
    for (const QString &pattern : only) {
        const QString trimmed = pattern.trimmed();
        if (trimmed.endsWith(QLatin1Char('*')) ? name.startsWith(trimmed.chopped(1)) : name == trimmed)
            return true;
    }
    return false;
}

} // namespace

QJsonArray mcpTools(const QStringList &only)
{
    QJsonArray tools;
    for (const Command &command : commands()) {
        if (!isMcpTool(command, only))
            continue;
        QJsonObject properties;
        QJsonArray required;
        for (const Param &param : command.params) {
            const QString type = param.type == ParamType::Integer ? QStringLiteral("integer")
                                 : param.type == ParamType::Flag  ? QStringLiteral("boolean")
                                                                  : QStringLiteral("string");
            properties.insert(param.name, QJsonObject{{QStringLiteral("type"), type},
                                                      {QStringLiteral("description"), QString(param.help).replace(QStringLiteral("(\"-\": standard input)"), QString())}});
            if (param.positional && param.required)
                required.append(param.name);
        }
        if (command.targetsDocument)
            properties.insert(QStringLiteral("doc"),
                              QJsonObject{{QStringLiteral("type"), QStringLiteral("string")},
                                          {QStringLiteral("description"), QStringLiteral("The document: an index from doc_list, a path or a file name (default: the active tab).")}});
        QString description = command.summary;
        if (!command.details.isEmpty())
            description += QLatin1Char(' ') + command.details;
        QJsonObject schema{{QStringLiteral("type"), QStringLiteral("object")}, {QStringLiteral("properties"), properties}};
        if (!required.isEmpty())
            schema.insert(QStringLiteral("required"), required);
        QJsonObject tool{{QStringLiteral("name"), toolName(command)},
                         {QStringLiteral("description"), description},
                         {QStringLiteral("inputSchema"), schema}};
        tool.insert(QStringLiteral("annotations"),
                    QJsonObject{{QStringLiteral("readOnlyHint"), command.level == Level::Read},
                                {QStringLiteral("destructiveHint"), command.level == Level::Danger}});
        tools.append(tool);
    }
    return tools;
}

const Command *mcpCommand(const QString &tool, const QJsonObject &arguments, QJsonObject *args, QString *problem, const QStringList &only)
{
    const Command *command = nullptr;
    for (const Command &candidate : commands())
        if (isMcpTool(candidate, only) && toolName(candidate) == tool)
            command = &candidate;
    if (!command) {
        *problem = QStringLiteral("Unknown tool \"%1\".").arg(tool);
        return nullptr;
    }
    for (auto it = arguments.begin(); it != arguments.end(); ++it) {
        if (it.key() == QLatin1String("doc") && command->targetsDocument) {
            args->insert(it.key(), it.value().isDouble() ? QString::number(it.value().toInteger()) : it.value().toString());
            continue;
        }
        const Param *param = nullptr;
        for (const Param &candidate : command->params)
            if (candidate.name == it.key())
                param = &candidate;
        if (!param) {
            *problem = QStringLiteral("\"%1\" has no argument \"%2\".").arg(tool, it.key());
            return nullptr;
        }
        const QJsonValue value = it.value();
        switch (param->type) {
        case ParamType::Integer:
            if (value.isDouble()) {
                args->insert(param->name, value.toInteger());
            } else {
                const QString text = value.toString();
                bool ok = false;
                const qlonglong number = text.startsWith(QLatin1String("0x"), Qt::CaseInsensitive) ? text.mid(2).toLongLong(&ok, 16)
                                                                                                    : text.toLongLong(&ok);
                if (!ok) {
                    *problem = QStringLiteral("\"%1\" needs a number.").arg(param->name);
                    return nullptr;
                }
                args->insert(param->name, number);
            }
            break;
        case ParamType::Flag:
            if (value.toBool() || value.toString() == QLatin1String("true"))
                args->insert(param->name, true);
            break;
        case ParamType::String:
        case ParamType::Text:
            args->insert(param->name, value.isString() ? value.toString() : value.isDouble() ? QString::number(value.toDouble(), 'g', 17) : value.toString());
            break;
        }
    }
    for (const Param &param : command->params) {
        if (param.positional && param.required && !args->contains(param.name)) {
            *problem = QStringLiteral("\"%1\" needs \"%2\".").arg(tool, param.name);
            return nullptr;
        }
    }
    return command;
}

QJsonObject schema()
{
    QJsonArray list;
    for (const Command &command : commands()) {
        QJsonArray params;
        for (const Param &param : command.params)
            params.append(QJsonObject{{QStringLiteral("name"), param.name},
                                      {QStringLiteral("type"), typeName(param.type)},
                                      {QStringLiteral("positional"), param.positional},
                                      {QStringLiteral("required"), param.required},
                                      {QStringLiteral("help"), param.help}});
        if (command.targetsDocument)
            params.append(QJsonObject{{QStringLiteral("name"), QStringLiteral("doc")},
                                      {QStringLiteral("type"), QStringLiteral("string")},
                                      {QStringLiteral("positional"), false},
                                      {QStringLiteral("required"), false},
                                      {QStringLiteral("help"), QStringLiteral("The document (default: the active tab).")}});
        list.append(QJsonObject{{QStringLiteral("command"), command.words()},
                                {QStringLiteral("id"), command.id},
                                {QStringLiteral("level"), levelName(command.level)},
                                {QStringLiteral("local"), command.local},
                                {QStringLiteral("summary"), command.summary},
                                {QStringLiteral("details"), command.details},
                                {QStringLiteral("usage"), usageLine(command)},
                                {QStringLiteral("params"), params}});
    }
    return {{QStringLiteral("program"), QStringLiteral("wplus")},
            {QStringLiteral("version"), QStringLiteral(WPLUS_VERSION)},
            {QStringLiteral("commands"), list}};
}

QString markdown()
{
    QString text = QStringLiteral(
        "# w+ command line\n\n"
        "<!-- Generated from src/cli/CliSpec.cpp by `wplus commands --markdown`; tst_cli checks that it is current. -->\n\n"
        "w+ can be controlled from a terminal, a script or an AI tool such as Claude Code. A command goes to the running w+ "
        "the same way a second start hands over its files (one w+ per user): no second window opens, the command line waits "
        "for the answer, prints it and ends. If no w+ runs, it is started first (not with `--no-start`).\n\n"
        "On Windows `wplus.exe` is a windowed program whose output never reaches a console; `wplus.com` next to it is the "
        "command line. Typed as `wplus` in a console, Windows takes `wplus.com` first.\n\n"
        "## Safety\n\n"
        "- The channel is a local socket (a named pipe on Windows) open only to the same user: no network port, so other "
        "users, other computers and web pages cannot reach it.\n"
        "- Remote control can be switched off in Preferences > General > Command Line; then the channel only takes files to open.\n"
        "- Passwords, keys and tokens in text that leaves w+ are replaced by placeholders (`«WPLUS_SECRET_1»`); words hidden "
        "by the BadWord filter come as `*`. Both on by default (the same preferences page). Placeholders sent back in text "
        "(edit insert/replace) are put back to their values.\n"
        "- Every change is one undo step. Commands that may lose data (closing a document with unsaved changes, saving over "
        "another file) ask the user in w+ first.\n"
        "- w+ shows each command in its status bar (except screenshot, so the picture does not show it).\n\n"
        "## Answers\n\n"
        "Text by default: a command that returns text prints it as it is, others print `name: value` lines (lists one line "
        "per entry). `--json` prints `{\"ok\": true, \"result\": ...}` or `{\"ok\": false, \"error\": \"...\"}`.\n\n"
        "Lines and columns count from 1 (a column is a character, as in the status bar); offsets are bytes from 0.\n\n"
        "Exit codes: 0 done, 1 w+ could not do it, 2 a mistake in the command line, 3 no w+ answered, 4 refused "
        "(remote control off, or the user said no).\n\n"
        "## Options for every command\n\n```\n");
    text += kGlobalOptions;
    text += QStringLiteral("```\n\n## Starting w+\n\n```\n") + kStartOptions + QStringLiteral("```\n\n## Commands\n\n");
    for (const Command &command : commands()) {
        text += QStringLiteral("### %1\n\n").arg(command.words());
        text += QStringLiteral("```\n%1\n```\n\n").arg(usageLine(command));
        text += command.summary + QStringLiteral("\n\n");
        if (!command.details.isEmpty())
            text += command.details + QStringLiteral("\n\n");
        for (const Param &param : command.params) {
            const QString name = param.positional ? QLatin1Char('<') + param.name + QLatin1Char('>') : QStringLiteral("--") + param.name;
            text += QStringLiteral("- `%1` (%2): %3\n").arg(name, typeName(param.type), param.help);
        }
        if (command.targetsDocument)
            text += QStringLiteral("- `--doc`: the document (default: the active tab).\n");
        if (!command.params.empty() || command.targetsDocument)
            text += QLatin1Char('\n');
        text += command.local ? QStringLiteral("Answered by the command line itself.\n\n")
                              : QStringLiteral("Level: %1.\n\n").arg(levelName(command.level));
    }
    return text;
}

QString formatText(const QJsonValue &result)
{
    const auto scalar = [](const QJsonValue &value) -> QString {
        if (value.isString())
            return value.toString();
        if (value.isBool())
            return value.toBool() ? QStringLiteral("yes") : QStringLiteral("no");
        if (value.isDouble()) {
            const double number = value.toDouble();
            return number == double(qint64(number)) ? QString::number(qint64(number)) : QString::number(number);
        }
        if (value.isNull() || value.isUndefined())
            return {};
        return QString::fromUtf8(QJsonDocument::fromVariant(value.toVariant()).toJson(QJsonDocument::Compact));
    };
    if (result.isObject()) {
        const QJsonObject object = result.toObject();
        if (object.contains(QStringLiteral("text")) && object.value(QStringLiteral("text")).isString()) {
            QString text = object.value(QStringLiteral("text")).toString();
            return text.endsWith(QLatin1Char('\n')) || text.isEmpty() ? text : text + QLatin1Char('\n');
        }
        QString out;
        for (auto it = object.begin(); it != object.end(); ++it) {
            if (it.value().isArray()) {
                out += it.key() + QStringLiteral(":\n");
                for (const QJsonValue &entry : it.value().toArray()) {
                    if (entry.isObject()) {
                        QStringList parts;
                        const QJsonObject item = entry.toObject();
                        for (auto field = item.begin(); field != item.end(); ++field)
                            parts << field.key() + QLatin1Char('=') + scalar(field.value());
                        out += QStringLiteral("  ") + parts.join(QStringLiteral("  ")) + QLatin1Char('\n');
                    } else {
                        out += QStringLiteral("  ") + scalar(entry) + QLatin1Char('\n');
                    }
                }
            } else {
                out += it.key() + QStringLiteral(": ") + scalar(it.value()) + QLatin1Char('\n');
            }
        }
        return out;
    }
    if (result.isArray())
        return formatText(QJsonObject{{QStringLiteral("entries"), result}});
    const QString text = scalar(result);
    return text.isEmpty() ? QString() : text + QLatin1Char('\n');
}

} // namespace wplus::cli

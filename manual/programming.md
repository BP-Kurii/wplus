[w+ manual](README.md) › [Areas of use](use-cases.md) › Programming and scripts

# Programming and scripts

w+ is deliberately an editor, not an IDE: it starts in a moment, opens anything, and has no project setup. For scripts, configuration and quick changes to source code it has what you need.

## Colors, structure, errors

About 35 languages are known (Batch, PowerShell, Shell, Python, PHP, JavaScript, TypeScript, C#, C/C++, Java, Go, Rust, SQL, Dockerfile, CMake, NSIS ...); the language is chosen by content and name, or by hand in the **Language** menu.

- **Folding** by brackets and blocks; **View › Tool Windows › Outline** lists functions and classes.
- **Syntax errors** (unclosed brackets and strings, a missing `;`) are underlined and listed in **View › Tool Windows › Syntax Errors**.
- **Hints** mark variables that are used but never set, labels that do not exist, programs that are not installed (in scripts); **View › Show › Show Hints** switches them.
- **Parameter names** are shown in front of the arguments of known functions (**View › Show › Show Parameter Names**).

## Writing code

- **Completion** offers the words, functions and variables of the file and the functions of the language's standard library, with their parameters.
- **Go To Definition** (`Ctrl+F12` or `Ctrl+Click`) jumps to where a function or variable is defined; **Navigate Back** (`Alt+Left`) returns.
- **Several cursors** (`Alt+Click`, `Ctrl+D`, `Alt+Drag` for a column) change many places at once.
- **Edit › Comment** (`Ctrl+/`), **Line Operations** (`Ctrl+Shift+D` duplicate, `Ctrl+Shift+Up/Down` move), **Go To Matching Bracket** (`Ctrl+Shift+B`).
- Indentation is detected from the file, and `.editorconfig` files are respected.

## Searching a project

**Search › Find in Files** (`Ctrl+Shift+F`) searches a folder with a filter (`*.cpp;*.h`), with regular expressions, and can replace in all files. **View › Tool Windows › Folder Tree** shows the project's files.

## Git

In a Git repository the **Git** menu appears: status, commit, pull, push, branches, the comparison with the last commit, the history of a file and who changed which line (**Blame**, or the annotation column). The change bar beside the line numbers shows what changed since the last commit. w+ uses the installed `git` program.

## Repeating work

- **Macros** (`Ctrl+Shift+R` to record, `Ctrl+Shift+E` to play) repeat edits; saved macros can run a program (a build, a formatter, a test) and show its output in the Output panel.
- **The command line** (`wplus`) opens files at a line from build scripts and lets AI tools such as Claude Code read and change your open documents ([Command line](command-line.md)).
- The optional **AI assistant** plugin chats about the open code and proposes changes as a comparison ([Included plugins](plugins.md)).

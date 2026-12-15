# Language descriptions

Each file describes one programming or script language. w+ reads the built-in ones and
those in the user's folder `languages` (Plugins → Programming Languages → Open the Folder of
Language Descriptions), and those of language packs (plugins, see the end of this file). A
file with the same `id` as a built-in one replaces it; after changes use "Reload Language
Descriptions".

```json
{
  "id": "batch",                       // required, unique
  "name": "Batch",                     // shown in the status bar and the Language menu
  "extensions": ["bat", "cmd"],        // without the dot
  "fileNames": ["makefile"],           // whole names (lower case), e.g. Makefile, Dockerfile
  "shebang": ["bash", "sh"],           // interpreters of a "#!" first line
  "firstLine": "^<\\?php",             // a first line that identifies the language
  "notFirstLine": "^<\\?xml",          // a first line that rules it out
  "contentMatch": "FUN_[0-9a-f]{6,}",  // found in the first 16 KB: wins even over the extension
                                       // (a kind of a language, e.g. decompiler output in .c files)
  "caseSensitive": false,              // for words, comments and blocks
  "identifier": "[A-Za-z_][\\w.]*",    // what a word is (default: letters, digits, _)
  "number": "...",                     // the number pattern (default covers 0x1F, 1.5e3, 10px)
  "lineComments": ["#", {"start": "rem", "word": true, "atLineStart": true}],
  "blockComments": [["/*", "*/"]],
  "strings": [{"open": "\"", "close": "\"", "escape": "\\", "multiLine": true, "interpolate": true}],
  "heredoc": "<<-?\\s*['\"]?([A-Za-z_]\\w*)['\"]?",   // group 1: the terminator line
  "rules": [{"match": "\\$[A-Za-z_]\\w*", "kind": "variable", "inStrings": true}],
  "words": {"keyword": ["if", "fi"], "type": [], "builtin": [], "constant": [], "directive": []},
  "brackets": "()[]{}",
  "operators": "+-*/%=<>!&|^~?:",
  "folding": {
    "brackets": "{(",                  // opening characters of the brackets that fold
    "blocks": [{"open": "Function", "close": "FunctionEnd", "atLineStart": true}],
    "indent": false                    // Python-like: a line ending with ":" and the deeper lines after it
  },
  "indentAfterColon": false,           // Enter after ":" indents one level deeper
  "displayFormat": {"open": "{", "close": "}", "separator": ";", "list": ",", "keepShort": 40}
                                       // View > Formatted View: rows after "{" and ";" and
                                       // around "}", indented by depth (not in strings and
                                       // comments; no separator rows inside parentheses or
                                       // square brackets, but blocks there still get rows);
                                       // "list": a row after each "," directly inside a block
                                       // (object literals); "keepShort": a block up to that many
                                       // bytes without blocks inside stays in one row; the file
                                       // is not changed; in HTML the scripts and styles too
  "addressLinks": ["\\bFUN_([0-9A-Fa-f]{4,16})\\b"]
                                       // names holding an address (group 1, hex): Ctrl+Click goes
                                       // there in an open program's hex view
}
```

Rules are tried in their order at every position before strings, numbers and words; each
is a regular expression matched at that position. Kinds: keyword, type, builtin,
program (programs a script calls: xcopy, git; colored apart from the builtins),
variable, directive, label, operator, string, number, comment, constant, tag, attribute,
key, link, punctuation, invalid. `inStrings` colors the rule's matches inside strings that
have `interpolate`.

Highlighting works line by line; comments, strings and heredocs over several lines are
found when the document is analysed (in the background) and drawn over the lines.

## Completion, hints and signatures

```jsonc
{
  "variables": {
    "use": "\\$(?<name>[A-Za-z_]\\w*)",   // matched where a variable token starts; group "name"
    "definitions": [
      "\\$(?<name>\\w+)\\s*=(?!=)",         // group "name" ...
      {"match": "\\bfunction\\b[^(]*\\((?<names>[^)]*)", "names": "\\$(?<name>\\w+)"}  // ... or several in "names"
    ],
    "builtins": ["this", "_GET"],          // never reported
    "ignore": "^[A-Z][A-Z0-9_]*$",         // names never reported (case-sensitive), e.g. environment variables
    "check": true,                          // hint at variables that are used but never set in the file
    "completion": [{"prefix": "%", "suffix": "%"}]   // how a variable is written when completed
  },
  "symbols": {
    "classes": "\\bclass\\s+(?<name>\\w+)",          // tested on the line that opens a block
    "namespaces": "^\\s*namespace\\b",               // blocks that count like the top level
    "functions": [{"match": "...(?<type>...)\\s+(?<name>\\w+)\\s*(?<params>\\([^)]*\\)?)", "where": "body"}],
    "fields": [{"match": "...", "where": "class"}],
    "members": ["\\bself\\.(?<name>\\w+)\\s*=(?!=)"],  // fields set inside a class's methods
    "memberAccess": ["self.", "this.", "$this->"]       // after these the own class's members are offered
  },
  "signatures": [{
    "match": "^\\s*(?:public\\s+)*(?<type>\\w+)\\s+(?<name>\\w+)$",  // the line up to the caret
    "where": "body",
    "ownLine": true,                                  // the default when the file shows no brace style
    "text": "(${caret}) {\n\t${return}\n}",
    "textOwnLine": "(${caret})\n{\n\t${return}\n}",
    "textInClass": "(self${caret}):\n\tpass",         // inside a class (Python)
    "return": "return ${value};",
    "values": {"int": "0", "bool": "false", "pointer": "NULL", "*": "default"},
    "noReturn": ["void"]
  }]
}
```

`where`: `any` (default), `body` (top level, namespace or class, not inside functions) or
`class` (class bodies only). A match whose name is a word of the language, or whose type
is a keyword, is ignored ("return x", "else if"). In signature texts `\n` starts a new line
with the indentation of the current one, leading tabs become one indentation level each,
`${caret}` is where the caret goes, and the line with `${return}` is left out when the type
has no value (void, or no `*` entry).

Every language also offers the words used in the file (at least 3 characters).

## Spelling

Spell checking looks only at the text in strings and comments. There the language's `words`
(keywords, builtins, constants) are never marked, nor the words in `spellIgnore`: programs and
other names the files use in strings, e.g. `"cmd /C ..."` in NSIS:

```jsonc
"spellIgnore": ["cmd", "php", "regsvr32", "msiexec"]
```

Checking a selection by hand ignores both lists.

## Checks of scripts and the command reference

```jsonc
{
  "programs": {
    "commands": ["(?:^|[&|(])\\s*(?<name>[^\\s&|()]+)"], // where a statement starts with a command
    "notCommand": "^[^\\s()]*\\)",        // matched at the name: not a command (shell case labels)
    "check": "windows",                    // "windows" or "unix": where programs are looked up in the PATH
    "known": ["ls", "grep"],               // never reported, offered in completion
    "pathVariables": ["%~dp0"]             // stand for the script's folder
  },
  "options": ["/"],                        // how options start ("--", "-", "/")
  "wordCharacters": "-",                   // more characters of words ("Get-ChildItem")
  "labels": {
    "definition": "^\\s*:(?<name>\\S+)",
    "uses": ["\\bgoto\\s+:?(?<name>\\S+)"],
    "builtins": ["eof"],
    "jumps": true                           // jump arguments of the reference are label uses (NSIS)
  },
  "includes": {
    "rules": [{"match": "^\\s*!include\\s+(?<name>\\S+)", "severity": "warning", "system": true, "macros": true}],
    "dirs": "^\\s*!addincludedir\\s+(?<name>\\S+)",
    "systemDirs": ["%ProgramFiles(x86)%/NSIS/Include"],  // %VARIABLES% are expanded
    "standard": ["LogicLib.nsh"]           // assumed to exist when no system folder is there
  },
  "macros": {"definition": "^\\s*!macro\\s+(?<name>\\S+)(?<params>.*)$", "use": "^\\s*!insertmacro\\s+(?<name>\\S+)(?<args>.*)$"},
  "conditions": {"match": "...(?<left>\\S+)\\s+(?<op>\\S+)\\s+(?<right>\\S+)", "text": ["=="], "number": ["="]}
}
```

Programs that are no word of the language, no function of the file and not known are
looked up next to the script and in the PATH (hint when missing). Includes are looked up
next to the script, in `dirs` and (with `system`) in `systemDirs`; macros of included
files count when `macros` is set.

The command reference of a language is `commands/<id>.json` (the user's own in
`<languages>/commands/` replaces the built-in one). It is read on first use:

```jsonc
{
  "commands": {
    "choice": {
      "syntax": "CHOICE [/C keys] [/N] ...",
      "summary": {"en": "Lets the user pick a key.", "de": "Lässt den Benutzer eine Taste wählen."},
      "parameters": {"/C": {"en": "The keys", "de": "Die Tasten"}},
      "arguments": [{"en": "jump if equal", "de": "Sprung bei gleich", "label": {"en": "equal", "de": "gleich"}, "jump": true}]
    }
  },
  "operators": {"==": {"en": "compares text", "de": "vergleicht Text"}}
}
```

Texts are a string or one per UI language. The reference gives tooltips (command,
option, every positional argument with its jump target), completion of commands and
options, and the parameter names shown in front of arguments on the cursor's line.

## Statements, redirections, programs and libraries

```jsonc
{
  // Parts of statements: the named groups get a color ("kind"), a grey name in front of
  // them on the caret's line ("label") and a tooltip ("text"); texts per UI language.
  "statements": [{
    "match": "\\bset\\s+/p\\s+(?<variable>[^=\\s]+)=(?<prompt>.*)",
    "parts": {"variable": {"kind": "variable", "label": {"en": "variable", "de": "Variable"}},
              "prompt": {"kind": "string", "label": {"en": "prompt", "de": "Eingabeaufforderung"}, "text": {"en": "..."}}}
  }],
  // Redirections: groups "op" and "target"; what each operator does (label and tooltip);
  // ghost text: after ">>" the target used before, after "2>&" the "1", and "together"
  // after a redirection to a file when the file does it so.
  "redirections": {
    "match": "(?<op>[0-9]?>>?(?:&[0-9])?|<)[ \\t]*(?<target>\"[^\"]*\"|[^\\s&|<>]+)?",
    "targetKind": "string",
    "operators": {">>": {"label": {"en": "append to"}, "text": {"en": "Appends the output to the file"}}},
    "duplicates": {"2>&": "1", ">&": "2"},
    "together": "2>&1"
  },
  "programs": {
    "highlight": true,          // program calls (bin\\tool.exe) colored as "program"
    "separators": "&|)"         // characters that end a statement on a line (default: the line end)
  },
  "labels": {"complete": ["\\bgoto\\s+:?(?<name>\\S*)$"]},  // the file's labels after these (the line up to the caret)
  // Loop variables and modifiers (Batch %%F, %%~nF, %~dp0): completion with descriptions.
  "modifiers": {
    "loopVariables": "\\bfor\\b.*?%%(?<name>[A-Za-z])\\s+in\\b",
    "forms": [{"prefix": "%%", "loop": true}, {"prefix": "%", "names": ["0", "1"]}],
    "items": [{"name": "~n", "en": "file name without extension", "de": "Dateiname ohne Endung"}]
  }
}
```

The command reference (`commands/<id>.json`) can also hold:

- `"value"` on a parameter: the option takes a value (`"-o": {"en": "...", "value": {"en": "file"}}`), shown
  as the name of the next argument; `"rest": true` on an argument that takes the rest of the statement.
- `"subcommands"`: commands of their own below a program (git commit, docker compose up), with their own
  parameters and arguments; completed after the program, described in tooltips.
- `"variables"`: what built-in variables hold (`"ERRORLEVEL": {"en": ...}`), for completion and tooltips.
- `"functions"`: the standard library (C, C++, C#, VB.NET): `"memcpy": {"signatures": ["(void *dest, const void
  *src, size_t count)"], "summary": {...}}`, keyed with qualifiers (`Console.WriteLine`, `std::sort`); used for
  the names of the arguments of a call, completion after `Console.` and tooltips. Overloads from short to long.
  Also JavaScript, TypeScript, Java, Python and PHP.
- `"methods"`: instance methods in the same form, keyed `Type.name` (`Array.prototype.map`, `str.split`,
  `PDO.prepare`); found for any `x.name(` or `$x->name(` by the name alone, after qualified functions and before
  plain ones (`s.format(` is `str.format`). The file's own functions and methods win. When several types have
  the name, the tooltip lists them and parameter names are shown only where all agree, unless one of
  `"preferredTypes": ["str", "list", "dict"]` has it (that one decides).
- `"extends": "javascript"`: also read that language's reference (TypeScript); the extending file's entries win.

Syntax errors, in the description itself:

- `"syntaxChecks": {"brackets": true, "strings": true, "semicolons": ["if", "else", ...]}`: brackets `( [ {`
  that are not closed (marked where the closing one is missing: after the code of the line, before a final `;`
  or `{`) or close nothing, one-line strings and block comments that are not closed, and (C#, Java) statements
  without `;`. `semicolons` lists the words after which a line needs none (`if (x)`, `else`, `get`, `class A`);
  a line needs one when it ends with a word, number, string or bracket inside a body with statements (not an
  initializer, enum or `new X {`) and the next line does not go on with it (`.Where(...)`, `+ b`, `where T`).
  `"blocks": true` also checks the block words of `folding.blocks` (`End If` missing, an `end` that closes
  nothing). On for C, C++, C#, Java, PHP, JavaScript, TypeScript, Python, Go, Swift, Objective-C,
  ActionScript, Lua, SQL, CSS, Papyrus, VB.NET, VBScript, Pascal and Ruby (block words: Lua, Papyrus, VB.NET,
  VBScript, Pascal, Ruby). Not for Batch, shells, PowerShell, Perl, Makefile, Dockerfile, CMake, NSIS, LaTeX,
  ASM and Rust: brackets and quotes are plain text in their commands (`echo (`, `don't`), Rust lifetimes (`'a`)
  look like open characters.
- Blocks in `folding.blocks`: `"unless"` (a regular expression: a line it matches opens no block, e.g. VB
  `If x Then y` or the one-line lambda `Function(x) x * 2`), `"notInside": "End Interface"` (no such block
  directly inside that one: interface members); `folding.lenientCloses`: `{"end.": "end"}` closes like `end`
  when a block is open and is no error otherwise.
- Rules: `"afterOperator": true` matches only where a value can start (line start, after an operator, `(`,
  `,`, `;` or a keyword): JavaScript `/regex/` but not `a / b`.
- Strings: `"nests": true` pairs the opening bracket inside (Ruby `%q(a (b) c)`).
- Strings: `"hole": "{"` (C# `$"..."`) or `"${"` (JavaScript templates): code up to `}` inside the string,
  whose quotes do not end it. Without `"close"` a string ends with its quotes without the prefix (`$"` with `"`).
- Line comments: `{"start": "#", "notFollowedBy": "["}` (PHP attributes `#[...]` are no comments).

Programs that scripts call have one file each in `programs/` (git.json, curl.json, printtext.json ...), shared
by Batch, PowerShell and Shell and preferred to a language's own entry; the user's own `<languages>/programs/`
comes first. Options of a program are recognized by their own first character (curl's `-o` also in Batch,
where options usually start with `/`); the exact spelling wins (`-o` before `-O`).

## Languages inside languages

```jsonc
"embedding": {
  "outside": "html",                                   // the text outside the code is HTML
  "code": [
    {"open": "<?php", "close": "?>"},                  // the described language itself (PHP)
    {"open": "<%", "close": "%>", "language": "vbscript"}  // or another language (ASP)
  ],
  "languageDirective": {                               // a directive that names the code's language
    "match": "<%@[^%]*\\bLanguage\\s*=\\s*\"?(?<name>\\w+)",
    "names": {"jscript": "javascript", "vbscript": "vbscript"}
  }
}
```

Each part is highlighted, analysed (folding, errors, symbols) and typed in its own language; the
described language only sees its own code. Languages are named like after a Markdown code fence
(a format id or a file extension: "html", "javascript", "css", "vbscript"). HTML itself embeds
JavaScript (also JSON and TypeScript by `type`) in `<script>` and CSS in `<style>`, CSS in `style="..."`
and JavaScript in `onclick="..."` and `href="javascript:..."`, so a PHP page
has PHP, HTML, JavaScript and CSS at once.

## Read on first use

At the start w+ reads only what finding a language needs: `id`, `name`, `extensions`,
`fileNames`, `shebang`, `firstLine`, `notFirstLine`, `contentMatch`, `caseSensitive` and `embedding`. The rest
(words, rules, patterns, checks ...) is read when a file of the language is opened, or when
another language embeds it and such a part exists (CSS and JavaScript in an HTML file). Opening
a C++ file reads C++ and nothing else.

Your own descriptions (the folder `languages`) are read completely at the start and after
"Reload Language Descriptions", so a mistake (an invalid pattern, an unknown kind) shows at once.
A mistake in a language pack's description shows in the status bar when the language is first
used; that language then colors nothing.

## Language packs and the engine for plugins

A plugin can bring languages in two ways; both get every feature of the built-in languages
(highlighting, folding, outline, syntax checks, completion, signature ghost text, tooltips and
argument names from a function reference). Plugin API 1.39, `wplus/PluginApi.h`.

- **Language pack** (no code of its own): the plugin calls
  `host.addLanguageDescriptions(":/mypack/languages")` in `initialize()` (a folder or a path in
  its resources). The folder holds `*.json` descriptions as described here, with `commands/<id>.json`
  and `programs/` beside them. Built-in descriptions are replaced by the packs' with the same `id`,
  the packs' by the user's own. Switching the plugin off removes its languages.
- **The engine** (a language with code of its own): `host.languageEngine()->createLanguage(json,
  folders, &error)` makes a format from one description. Keep it in a class derived from
  `ForwardingFormat` and override only what you add, e.g. `analyzeFile()` to append errors of a
  real parser, `complete()` for more suggestions; register it with `host.addFormat()`.
  `languageEngine()` starts "Programming Languages" if it is not running yet and is nullptr while
  the user switched it off.

`tests/plugins/languagepack` is a complete example of both (checked by `tst_languagepacks`).

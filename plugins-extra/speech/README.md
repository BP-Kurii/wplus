# Speech plugin for w+

Voice commands and dictation, recognized locally on this computer with whisper.cpp (Vosk follows).
Not part of w+ and not shipped with it: a project of its own that builds against w+'s public
plugin API (`src/pluginapi/wplus/PluginApi.h`, API 1.41 or newer).

## Use

Two buttons at the end of w+'s toolbar, only one can be on:

- **Microphone (voice commands):** say what w+ should do, in German or English:
  - "Suche nach dem Wort Error" / "Find the word error" (the Find dialog's search, F3 continues)
  - "Zähle das Wort Error", "Wie oft kommt Warning vor?" / "Count the word error" (status bar)
  - "Füge die Überschrift Offene Todos hinzu", "Zweite Überschrift Installation",
    "Überschrift Ebene 3: Details" / "Add a heading Open issues" (Markdown `#`, HTML `<hN>`,
    LaTeX `\section`, otherwise the text on a line of its own)
  - "Füge eine Property Count mit Getter und Setter ein", "... Eigenschaft Name vom Typ String
    nur mit Getter" / "Add a property max count without setter" (C#, VB.NET, Java, C++, PHP,
    JavaScript, TypeScript, Python; without a type it is guessed from the name)
  - "Neue Zeile", "Neuer Absatz" / "New line", "New paragraph"
  - "Wort markieren", "Zeile markieren" / "Select word", "Select line"; "Markiere das Wort Error"
    finds and selects it
  - several in a row, separated by a pause, "und", "dann": "Wort markieren, Ausschneiden, Neues
    Dokument, Einfügen" (only when every part is a command)
  - every menu command by its name or path as the menus show it: "Speichern", "Alles auswählen",
    "Datei alle schließen", "Führe Speichern unter aus"; switches with "an"/"aus"
    ("Zeilenumbruch an"); when several commands have the name, the status bar lists them
  - an entry of a submenu: "Setze Kodierung auf UTF-8", "Konvertiere nach UTF-8", "Stelle
    Sprache auf C++" (also "Zeh Plus Plus", "Zeh Scharp", "Bätsch"), "Sprache JSON" / "Set
    language to C sharp"
  - in a dialog (API manager, preferences): its buttons, check boxes, tabs and fields by their
    labels: "Neue API", "Klicke auf OK", "Reiter Allgemein", "Zeilenumbruch aus", "Feld Name";
    dictation then writes into the focused field
  - "Diktat starten", "Beginne Diktat", "Diktieren" / "Start dictation" switches to dictation
    (Whisper often hears "Zitat": that works too), "Befehle beenden" / "Stop listening" ends.
- **Both modes:** "Lösche den letzten Satz" / "... das letzte Wort", "... die letzte Zeile",
  "... den letzten Absatz", "Streiche den letzten Punkt" (the last list item, else the period);
  "Schreibe schönes fett/kursiv", "Unterstreiche schönes", "Streiche schönes durch" (the last
  "schönes" before the cursor; Markdown, HTML, LaTeX). Also the other way round ("Letzten Satz
  löschen", "schönes fett machen") and with polite words ("Kannst du bitte endlich ...").
- **Dictation:** writes what you say at the cursor. Whisper sets punctuation and capitals itself.
  A sentence of its own is a command: "Neue Zeile" / "Zeilenumbruch", "Neuer Absatz" (two line
  breaks), "Zitat" ... "Zitat Ende" (a `> ` block in Markdown, quotation marks elsewhere),
  "Auflistung" ... "Auflistung Ende" (one `- ` item per sentence, without its period).
  "Beende Transkript" / "End transcript" (at the end of an utterance) or the button ends it.

### Your own commands

Put JSON files into `<w+ data>/speech/commands` (Preferences > Plugins > Speech > Open Folder;
an example is `examples/commands.json`). They are read each time the microphone is switched on.

```json
{"commands": [
    {"say": ["Feierabend", "Schluss für heute"], "do": ["Alles speichern", "Alle schließen"]},
    {"say": "Sichern", "command": "save"},
    {"say": "Signatur", "insert": "Viele Grüße\nIhr Name", "dictation": true},
    {"say": "Ticket {nummer}", "insert": "JIRA-{nummer}"},
    {"say": "Suche Ticket {nummer}", "do": "Suche nach JIRA-{nummer}"}
]}
```

- `say`: one phrase or several. Case and punctuation do not matter; `{name}` takes one or more
  words, which the action gets at the same `{name}`.
- Exactly one action: `command` (a command's id, as in Preferences > Keyboard, or its menu
  name), `do` (spoken commands one after another, as if you said them; your own commands are not
  used there), `insert` (text at the cursor, `\n` for a new line).
- `dictation: true`: also works as a sentence of its own while dictating (`insert`, `command`).
- `language`: `"de"` or `"en"` when it is meant for one recognition language only.

Your phrases come before everything else, so "Kopieren" can mean something else for you. A
phrase is also found when one word was misheard a little. Mistakes in the files are shown in the
status bar and on the preferences page.

Other plugins can offer voice commands too (plugin API 1.47: `VoiceCommandProvider`, handed out
through `Plugin::extension(kVoiceCommandsExtension)`). They come after w+'s own phrases and the
menu names.

While the microphone is on, a level meter at the right of the status bar shows what arrives
(green: heard as speech). `<w+ data>/speech/speech.log` records each session: model,
microphone, every utterance with its length, level, the time to recognize it and the text. For a
closer look, Preferences can keep the last 10 utterances as WAV files in
`<w+ data>/speech/recordings`.

On the processor, "Small" recognizes a short sentence in about half a second (fast recognition
of short sentences, on by default), "Base" faster and a little worse; large models want a
graphics card. The model stays loaded until 10 minutes after its last use.

Preferences > Plugins > Speech: engine, microphone, model (download), language, graphics card. Models are
stored in `<w+ data>/speech/models`. The first start offers to download "Whisper Small"
(466 MB); "Large v3 Turbo (q5)" recognizes German best and wants a graphics card.

## Build

The plugin must match w+: same compiler, same Qt, same configuration (Debug w+ needs a Debug
plugin; whisper and ggml are optimized in both).

Windows (Visual Studio 2026, Qt 6.8.3):

    cmake --preset windows
    cmake --build --preset windows            # or windows-release for a Release w+

Linux (Ninja; with the CUDA toolkit installed, the CUDA backend is built too):

    cmake --preset linux
    cmake --build --preset linux

The result is the folder `build/speech-<platform>/<config>/speech` (the plugin, whisper,
ggml and its backends). Copy that folder into w+'s `plugins` folder: next to the program, or
`<w+ data>/plugins` (e.g. `%APPDATA%/wplus/wplus/plugins` on Windows, or the `data` folder of a
portable w+). w+ lists it under Preferences > Plugins.

### Graphics cards

ggml's compute backends are separate libraries loaded at run time; one whose driver or runtime
is missing is skipped, and the CPU is used. Preferences shows what was found.

- CUDA (NVIDIA): built when the CUDA toolkit is found (`-DWPLUS_SPEECH_CUDA=ON/OFF` to force).
- Vulkan (NVIDIA, AMD, Intel): built when the Vulkan SDK with glslc is found
  (`-DWPLUS_SPEECH_VULKAN=ON/OFF`).
- The CPU code is built for every x86-64 CPU; ggml picks the best variant at run time.

## Tests

`tst_speech` (in the output folder) needs no microphone. With `WPLUS_SPEECH_MODEL=<model .bin>`
it also recognizes `tests/data/jfk.wav`.

## Layout

- `src/Segmenter`: cuts the microphone's samples into utterances at pauses
- `src/Dictation`: the text of an utterance in dictation: spaces, the stop phrase, Whisper's
  hallucinations in silence ("Untertitelung des ZDF")
- `src/VoiceCommands`: the command grammar and the inserted code (headings, properties)
- `src/CustomCommands`: the user's commands in JSON and the other plugins', matched with placeholders
- `src/WhisperRecognizer`: whisper.cpp and its backends
- `src/SpeechSession`: microphone (miniaudio) and the worker thread
- `src/SpeechPlugin`: the buttons, modes, inserting text, model downloads, the log
- `src/LevelMeter`: the level in the status bar
- `third_party/`: whisper.cpp and miniaudio (see THIRD-PARTY-NOTICES.md)

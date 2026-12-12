"""German texts of the assistant plugin, filled into its .ts files.

Run after `cmake --build --preset windows --target update_translations` (inside
plugins-extra/assistant) whenever texts change:

    python -I tools/translations_de.py

The texts of the plugin are unique, so they are listed by source text alone.
org.wplus.assistant_en.ts only holds the English plural forms of texts with %n.
tst_assistant fails while any text is untranslated.
"""

import json
import pathlib
import sys
import xml.etree.ElementTree as ET

GERMAN = {
    # Security (git protection, chat links)
    "Do not run git in repositories whose own configuration starts programs": "git nicht in Repositorys ausführen, deren eigene Konfiguration Programme startet",
    "A repository from a download or an archive can name programs in its .git/config (filters, textconv, gpg) that git starts when the model reads the repository's history.": "Ein Repository aus einem Download oder einem Archiv kann in seiner .git/config Programme nennen (Filter, textconv, gpg), die git startet, wenn das Modell die Historie des Repositorys liest.",
    "(none)": "(keines)",
    "Open Link": "Link öffnen",
    "The link starts the program registered for \"%1:\" links.": "Der Link startet das Programm, das für „%1:“-Links registriert ist.",
    # The panel
    "The model that answers": "Das Modell, das antwortet",
    "How thoroughly Claude thinks (more effort: better answers to hard questions, slower and dearer)":
        "Wie gründlich Claude nachdenkt (mehr Aufwand: bessere Antworten auf schwierige Fragen, langsamer und teurer)",
    "Effort: default": "Aufwand: Standard",
    "New Chat": "Neuer Chat",
    "Start a new chat (the model forgets this one)": "Einen neuen Chat beginnen (das Modell vergisst diesen)",
    "Ask about the document, have text written or rewritten, get code explained.\n\n"
    "The project's CLAUDE.md / AGENTS.md (in the document's folder and above) is sent along.":
        "Fragen Sie zum Dokument, lassen Sie Text schreiben oder umschreiben, lassen Sie sich Code erklären.\n\n"
        "Die CLAUDE.md / AGENTS.md des Projekts (im Ordner des Dokuments und darüber) wird mitgeschickt.",
    "What the editor sends with the question": "Was der Editor mit der Frage schickt",
    "Send nothing": "Nichts mitschicken",
    "Send the selection": "Die Auswahl mitschicken",
    "Send the document": "Das Dokument mitschicken",
    "Your question (Enter sends, Shift+Enter starts a new line)":
        "Ihre Frage (Eingabe sendet, Umschalt+Eingabe beginnt eine neue Zeile)",
    "Insert Answer": "Antwort einfügen",
    "Puts the answer's first code block (or the whole answer) at the cursor, in place of the selection":
        "Setzt den ersten Codeblock der Antwort (oder die ganze Antwort) an der Schreibmarke ein, anstelle der Auswahl",
    "Show as Comparison": "Als Vergleich zeigen",
    "The answer's code next to the selection (or the document): take it over piece by piece, all of it, or discard it":
        "Der Code der Antwort neben der Auswahl (oder dem Dokument): Stück für Stück übernehmen, ganz übernehmen oder verwerfen",
    "Send": "Senden",
    "%1 % of the 5-hour limit used": "%1 % des 5-Stunden-Limits verbraucht",
    "%1 % of the weekly limit used": "%1 % des Wochenlimits verbraucht",
    "%1 % of the limit used (%2)": "%1 % des Limits verbraucht (%2)",
    "The model declined to answer this.": "Das Modell hat die Antwort darauf abgelehnt.",
    "The answer was cut off: it reached the token limit (Preferences > Plugins > Assistant).":
        "Die Antwort wurde abgeschnitten: Sie hat die Token-Grenze erreicht (Einstellungen > Plugins > Assistent).",
    "%n proposal(s) opened as a comparison: take them over piece by piece (Parallel menu), all, or discard them": (
        "%n Vorschlag als Vergleich geöffnet: Stück für Stück übernehmen (Menü Parallel), ganz übernehmen oder verwerfen",
        "%n Vorschläge als Vergleich geöffnet: Stück für Stück übernehmen (Menü Parallel), ganz übernehmen oder verwerfen"),
    "opened as a comparison: take it over piece by piece (Parallel menu), all of it, or discard it":
        "als Vergleich geöffnet: Stück für Stück übernehmen (Menü Parallel), ganz übernehmen oder verwerfen",
    "No model: set one up in Preferences > Plugins > Assistant":
        "Kein Modell: Richten Sie eines unter Einstellungen > Plugins > Assistent ein",
    "Stop": "Anhalten",
    "Claude Code reads CLAUDE.md itself": "Claude Code liest die CLAUDE.md selbst",
    "It runs in %1 and reads files only through w+'s tools, which mask secrets":
        "Es läuft in %1 und liest Dateien nur über die Werkzeuge von w+, die Geheimnisse maskieren",
    "It runs in %1 and may read files there (Read, Glob, Grep), nothing else":
        "Es läuft in %1 und darf dort Dateien lesen (Read, Glob, Grep), sonst nichts",
    "No CLAUDE.md / AGENTS.md": "Keine CLAUDE.md / AGENTS.md",
    "None was found in the document's folder or above it": "Im Ordner des Dokuments und darüber wurde keine gefunden",
    " (only its start: too long)": " (nur der Anfang: zu lang)",
    "Context: %1": "Kontext: %1",
    "with the selection of %1": "mit der Auswahl aus %1",
    "with the first %1 KB of %2": "mit den ersten %1 KB von %2",
    "with %1": "mit %1",
    "No model is set up: Preferences > Plugins > Assistant.":
        "Es ist kein Modell eingerichtet: Einstellungen > Plugins > Assistent.",
    "w+ is offline: only models on this computer or in the local network can be used (Preferences > Network).":
        "w+ ist offline: Nur Modelle auf diesem Computer oder im lokalen Netz können verwendet werden (Einstellungen > Netzwerk).",
    "There is no API key for %1: Preferences > Plugins > Assistant.":
        "Für %1 gibt es keinen API-Schlüssel: Einstellungen > Plugins > Assistent.",
    "A secret pattern is not valid and is left out: %1": "Ein Geheimnis-Muster ist ungültig und wird ausgelassen: %1",
    "Proposal (%1)": "Vorschlag (%1)",
    "Stopped.": "Angehalten.",
    "w+'s tools for Claude Code could not be started (no local port)":
        "Die Werkzeuge von w+ für Claude Code konnten nicht gestartet werden (kein lokaler Port)",
    "Assistant tools: %1": "Assistent-Werkzeuge: %1",
    "No document to insert into": "Kein Dokument zum Einfügen",
    "The document is read-only": "Das Dokument ist schreibgeschützt",
    "The selection changed meanwhile: select the text again and use \"Show as Comparison\"":
        "Die Auswahl hat sich inzwischen geändert: Wählen Sie den Text erneut aus und verwenden Sie „Als Vergleich zeigen“",
    "The answer has no code block to compare": "Die Antwort hat keinen Codeblock zum Vergleichen",
    "No document to compare with": "Kein Dokument zum Vergleichen",
    "The comparison could not be opened": "Der Vergleich konnte nicht geöffnet werden",
    "You": "Sie",
    "%n secret(s) replaced by placeholders before sending": (
        "%n Geheimnis vor dem Senden durch einen Platzhalter ersetzt",
        "%n Geheimnisse vor dem Senden durch Platzhalter ersetzt"),
    "thinking...": "denkt nach …",
    "waiting for the answer...": "wartet auf die Antwort …",

    # The plugin
    "Assistant": "Assistent",
    "Assistant: chat with an AI model about the document": "Assistent: mit einem KI-Modell über das Dokument chatten",
    "Show Assistant": "Assistent anzeigen",
    "The assistant's model: click to switch": "Das Modell des Assistenten: zum Wechseln klicken",
    "No model: Preferences > Plugins > Assistant": "Kein Modell: Einstellungen > Plugins > Assistent",
    "Chat with Claude, ChatGPT, Gemini or a local model (Ollama) about the document; the project's CLAUDE.md is sent along.":
        "Chat mit Claude, ChatGPT, Gemini oder einem lokalen Modell (Ollama) über das Dokument; die CLAUDE.md des Projekts "
        "wird mitgeschickt.",

    # The settings page
    "Models": "Modelle",
    "Add Server...": "Server hinzufügen …",
    "An OpenAI-compatible server: LM Studio, llama.cpp, vLLM, OpenRouter, a company proxy":
        "Ein OpenAI-kompatibler Server: LM Studio, llama.cpp, vLLM, OpenRouter, ein Firmen-Proxy",
    "Remove": "Entfernen",
    "Delete Key": "Schlüssel löschen",
    "One model per line, the first is the default": "Ein Modell je Zeile, das erste ist der Standard",
    "Fetch Models": "Modelle abrufen",
    "Name:": "Name:",
    "Type:": "Art:",
    "Address:": "Adresse:",
    "API key:": "API-Schlüssel:",
    "Models:": "Modelle:",
    "The key is kept in w+'s secret store (the system keychain or the encrypted vault, see Preferences > API), never in "
    "a file. Check a provider in the list to use it.":
        "Der Schlüssel liegt im Geheimnisspeicher von w+ (der Schlüsselbund des Systems oder der verschlüsselte Tresor, "
        "siehe Einstellungen > API), nie in einer Datei. Haken Sie einen Anbieter in der Liste an, um ihn zu verwenden.",
    "Instructions": "Anweisungen",
    "Added to every chat, e.g. \"I work with Symfony 7 and PHP 8.3.\"":
        "Wird jedem Chat hinzugefügt, z. B. „Ich arbeite mit Symfony 7 und PHP 8.3.“",
    "Your instructions:": "Ihre Anweisungen:",
    "Send the project's instruction files along (from the document's folder and above)":
        "Die Anweisungsdateien des Projekts mitschicken (aus dem Ordner des Dokuments und darüber)",
    "Files:": "Dateien:",
    "The longest answer (Claude); longer ones are cut off": "Die längste Antwort (Claude); längere werden abgeschnitten",
    "Longest answer (tokens):": "Längste Antwort (Token):",
    "Show a revised version of the text as a comparison right away":
        "Eine überarbeitete Fassung des Textes gleich als Vergleich zeigen",
    "When the answer's code is mostly the selection or document sent along (e.g. \"comment the variables\"): your "
    "document on the left, the answer on the right, to take over piece by piece":
        "Wenn der Code der Antwort überwiegend die mitgeschickte Auswahl oder das Dokument ist (z. B. „kommentiere die "
        "Variablen“): Ihr Dokument links, die Antwort rechts, Stück für Stück zu übernehmen",
    "Claude Code": "Claude Code",
    "None": "Keine",
    "A selection: reading, finding, pointing": "Eine Auswahl: lesen, finden, zeigen",
    "All commands": "Alle Befehle",
    "w+'s command line tools:": "Werkzeuge der w+-Kommandozeile:",
    "Besides the assistant's own tools, Claude Code gets w+'s command line (\"wplus mcp\"): the selection reads outlines, "
    "JSONPath/XPath, error lists, search results, comparisons and binary files (reverse engineering), points at places and "
    "waits; with all commands it can also change documents and settings at once, without a proposal. Needs Preferences > "
    "General > Command line; secrets are masked there by its own setting.":
        "Neben den eigenen Werkzeugen des Assistenten bekommt Claude Code die w+-Kommandozeile („wplus mcp“): Die Auswahl "
        "liest Gliederungen, JSONPath/XPath, Fehlerlisten, Suchergebnisse, Vergleiche und Binärdateien (Reverse Engineering), "
        "zeigt auf Stellen und wartet; mit allen Befehlen kann es außerdem Dokumente und Einstellungen sofort ändern, ohne "
        "Vorschlag. Braucht Einstellungen > Allgemein > Kommandozeile; Geheimnisse maskiert dort deren eigene Einstellung.",
    "Secrets": "Geheimnisse",
    "Replace passwords, keys and tokens by placeholders before sending":
        "Passwörter, Schlüssel und Tokens vor dem Senden durch Platzhalter ersetzen",
    "In the question, the text sent along, the instruction files and the tools' results; the answers and proposals get "
    "the real values back. The values stay in memory only, for one chat. Claude Code then reads files only through w+'s "
    "tools (it still reads CLAUDE.md itself). The detection is a guess: it finds common names and formats, not every "
    "secret.":
        "In der Frage, dem mitgeschickten Text, den Anweisungsdateien und den Ergebnissen der Werkzeuge; Antworten und "
        "Vorschläge bekommen die echten Werte zurück. Die Werte bleiben nur im Speicher, für einen Chat. Claude Code liest "
        "Dateien dann nur über die Werkzeuge von w+ (die CLAUDE.md liest es weiterhin selbst). Die Erkennung ist eine "
        "Schätzung: Sie findet übliche Namen und Formate, nicht jedes Geheimnis.",
    "Your own patterns, one regular expression per line; with a group, only the group is replaced, e.g. "
    "customer_id=(\\d+)":
        "Eigene Muster, ein regulärer Ausdruck je Zeile; mit einer Gruppe wird nur die Gruppe ersetzt, z. B. "
        "customer_id=(\\d+)",
    "Patterns:": "Muster:",
    "Your tools": "Eigene Werkzeuge",
    "HTTP requests (also through the API menu, with its environment) and w+ commands the model may use, one JSON file "
    "each in %1 (see the plugin's README). Requests other than GET and every command are only run after you agreed.":
        "HTTP-Anfragen (auch über das API-Menü, mit seiner Umgebung) und w+-Befehle, die das Modell verwenden darf, je eine "
        "JSON-Datei in %1 (siehe README des Plugins). Anfragen außer GET und jeder Befehl werden erst nach Ihrer "
        "Zustimmung ausgeführt.",
    "None yet.": "Noch keine.",
    "Found: %1": "Gefunden: %1",
    "Open Folder": "Ordner öffnen",
    "deleted when you click OK": "wird beim Klick auf OK gelöscht",
    "empty: \"claude\" on the PATH (%1)": "leer: „claude“ im PATH (%1)",
    "not found": "nicht gefunden",
    "The path of the claude program; signed in with your Claude subscription (claude /login)":
        "Der Pfad des Programms claude; angemeldet mit Ihrem Claude-Abo (claude /login)",
    "The address of the server": "Die Adresse des Servers",
    "not needed": "nicht nötig",
    "unchanged (type a new one to replace it)": "unverändert (zum Ersetzen einen neuen eingeben)",
    "Claude Code's names: they always mean the newest model": "Die Namen von Claude Code: Sie meinen immer das neueste Modell",
    "w+ is offline": "w+ ist offline",
    "Type the API key first": "Geben Sie zuerst den API-Schlüssel ein",
    "Fetching...": "Wird abgerufen …",
    "Failed: %1": "Fehlgeschlagen: %1",
    "%n model(s)": ("%n Modell", "%n Modelle"),
    "Add Server": "Server hinzufügen",
    "Address of the OpenAI-compatible server (LM Studio: http://localhost:1234):":
        "Adresse des OpenAI-kompatiblen Servers (LM Studio: http://localhost:1234):",
    "Server %1": "Server %1",
    "The API key for %1 could not be stored": "Der API-Schlüssel für %1 konnte nicht gespeichert werden",
    "Claude Code (subscription)": "Claude Code (Abo)",
    "OpenAI-compatible": "OpenAI-kompatibel",

    # The chat session
    "without w+'s tools: the model cannot use them": "ohne die Werkzeuge von w+: Das Modell kann sie nicht verwenden",
    "Claude Code (the program \"claude\") was not found. Install it, or give its path in the preferences.":
        "Claude Code (das Programm „claude“) wurde nicht gefunden. Installieren Sie es oder geben Sie seinen Pfad in den "
        "Einstellungen an.",
    "Claude Code could not be started: %1": "Claude Code konnte nicht gestartet werden: %1",
    "Claude Code ended with code %1": "Claude Code endete mit Code %1",
}

# English is the source language: (singular, plural) of the %n texts.
ENGLISH = {
    "%n proposal(s) opened as a comparison: take them over piece by piece (Parallel menu), all, or discard them": (
        "%n proposal opened as a comparison: take it over piece by piece (Parallel menu), all of it, or discard it",
        "%n proposals opened as a comparison: take them over piece by piece (Parallel menu), all, or discard them"),
    "%n secret(s) replaced by placeholders before sending": (
        "%n secret replaced by a placeholder before sending",
        "%n secrets replaced by placeholders before sending"),
    "%n model(s)": ("%n model", "%n models"),
}


def fill(path, texts):
    tree = ET.parse(path)
    missing = []
    for context in tree.getroot().findall("context"):
        for message in context.findall("message"):
            source = message.find("source").text
            translation = message.find("translation")
            if source not in texts:
                missing.append(source)
                continue
            text = texts[source]
            if message.get("numerus") == "yes":
                if not isinstance(text, tuple):
                    missing.append(source + " (needs plural forms)")
                    continue
                for form in list(translation):
                    translation.remove(form)
                for form in text:
                    ET.SubElement(translation, "numerusform").text = form
            else:
                translation.text = text
            translation.attrib.pop("type", None)
    ET.indent(tree, space="    ")
    with open(path, "wb") as file:
        file.write(b'<?xml version="1.0" encoding="utf-8"?>\n<!DOCTYPE TS>\n')
        tree.write(file, encoding="utf-8", xml_declaration=False)
        file.write(b"\n")
    return missing


def main():
    folder = pathlib.Path(__file__).resolve().parent.parent / "translations"
    missing = fill(folder / "org.wplus.assistant_de.ts", GERMAN)
    missing += fill(folder / "org.wplus.assistant_en.ts", ENGLISH)
    # The other languages w+ ships: tools/texts/<language>.json, source text -> text,
    # or a list of plural forms.
    for path in sorted((folder.parent / "tools" / "texts").glob("*.json")):
        texts = json.loads(path.read_text(encoding="utf-8"))
        texts = {source: tuple(text) if isinstance(text, list) else text for source, text in texts.items()}
        missing += fill(folder / f"org.wplus.assistant_{path.stem}.ts", texts)
    for source in missing:
        print("untranslated:", source)
    return 1 if missing else 0


if __name__ == "__main__":
    sys.exit(main())

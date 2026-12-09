// Tests of the speech plugin without a microphone: utterances cut at pauses, the dictation's
// text handling, and (when a model is given) whisper.cpp on a recorded file.

#include "CustomCommands.h"
#include "Dictation.h"
#include "Models.h"
#include "Segmenter.h"
#include "VoiceCommands.h"
#include "WavFile.h"
#include "WhisperRecognizer.h"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QTemporaryDir>
#include <QtTest>

#include <cmath>

using namespace speech;

namespace {

// `ms` of silence (a little noise) or of a 220 Hz tone.
void append(std::vector<float> &out, int ms, bool tone)
{
    const int count = Segmenter::kSampleRate * ms / 1000;
    for (int i = 0; i < count; ++i) {
        const float noise = float((i * 7919) % 200 - 100) / 100000.0f; // about 0.001
        out.push_back(tone ? 0.3f * float(std::sin(2 * 3.14159265358979 * 220 * i / Segmenter::kSampleRate)) : noise);
    }
}

} // namespace

class TestSpeech : public QObject
{
    Q_OBJECT

private slots:
    void utterancesAreCutAtPauses()
    {
        std::vector<float> audio;
        append(audio, 1000, false);
        append(audio, 800, true);
        append(audio, 400, false); // a short pause stays inside the utterance
        append(audio, 600, true);
        append(audio, 1500, false);
        append(audio, 900, true);
        append(audio, 1000, false);
        Segmenter segmenter;
        std::vector<Segmenter::Utterance> out;
        // In pieces like from the microphone.
        for (size_t at = 0; at < audio.size(); at += 1600)
            segmenter.feed(audio.data() + at, std::min<size_t>(1600, audio.size() - at), out);
        segmenter.flush(out);
        QCOMPARE(out.size(), size_t(2));
        const auto ms = [](const Segmenter::Utterance &u) { return int(u.samples.size() * 1000 / Segmenter::kSampleRate); };
        // 800 + 400 + 600 of speech, with up to 200 ms of quiet on each side.
        QVERIFY2(ms(out[0]) >= 1800 && ms(out[0]) <= 2300, qPrintable(QString::number(ms(out[0]))));
        QVERIFY2(out[0].pauseBeforeMs >= 700 && out[0].pauseBeforeMs <= 1100, qPrintable(QString::number(out[0].pauseBeforeMs)));
        QVERIFY2(out[1].pauseBeforeMs >= 1100 && out[1].pauseBeforeMs <= 1600, qPrintable(QString::number(out[1].pauseBeforeMs)));
        QVERIFY2(ms(out[1]) >= 900 && ms(out[1]) <= 1400, qPrintable(QString::number(ms(out[1]))));
    }

    void quietSpeechIsKept()
    {
        // A real recording at a headset's low level with background noise (a first try
        // 2026-11-27: soft syllables raised the noise estimate until speech counted as quiet, so
        // "ein Test" was cut off and a whole sentence was lost).
        QString error;
        const std::vector<float> speech = readWav(QStringLiteral(SPEECH_TEST_DATA "/jfk.wav"), &error);
        QVERIFY2(!speech.empty(), qPrintable(error));
        const int speechMs = int(speech.size() * 1000 / Segmenter::kSampleRate);
        for (const float gain : {1.0f, 0.1f, 0.03f}) {
            std::vector<float> audio;
            append(audio, 1500, false);
            for (const float sample : speech)
                audio.push_back(sample * gain + float((audio.size() * 7919) % 200 - 100) / 100000.0f);
            append(audio, 1500, false);
            Segmenter segmenter;
            std::vector<Segmenter::Utterance> out;
            for (size_t at = 0; at < audio.size(); at += 480)
                segmenter.feed(audio.data() + at, std::min<size_t>(480, audio.size() - at), out);
            segmenter.flush(out);
            int kept = 0;
            for (const Segmenter::Utterance &u : out)
                kept += int(u.samples.size() * 1000 / Segmenter::kSampleRate);
            QVERIFY2(kept >= speechMs * 85 / 100, qPrintable(QStringLiteral("gain %1: %2 of %3 ms kept in %4 utterances")
                                                                 .arg(gain).arg(kept).arg(speechMs).arg(out.size())));
        }
    }

    void clicksAreNoUtterances()
    {
        std::vector<float> audio;
        append(audio, 500, false);
        append(audio, 60, true); // a click
        append(audio, 1500, false);
        Segmenter segmenter;
        std::vector<Segmenter::Utterance> out;
        segmenter.feed(audio.data(), audio.size(), out);
        segmenter.flush(out);
        QVERIFY(out.empty());
    }

    void dictationText()
    {
        // A space before the text, unless at a line start or after a space.
        QCOMPARE(Dictation::process(QStringLiteral(" Hallo Welt."), QChar('.')).insert, QStringLiteral(" Hallo Welt."));
        QCOMPARE(Dictation::process(QStringLiteral("Hallo Welt."), QChar('\n')).insert, QStringLiteral("Hallo Welt."));
        QCOMPARE(Dictation::process(QStringLiteral("Hallo Welt."), QChar()).insert, QStringLiteral("Hallo Welt."));
        // The stop phrase ends the dictation; the words before it are still written.
        DictationStep step = Dictation::process(QStringLiteral("Das war es für heute. Beende Transkript."), QChar(' '));
        QVERIFY(step.stop);
        QCOMPARE(step.insert, QStringLiteral("Das war es für heute."));
        step = Dictation::process(QStringLiteral("End transcript!"), QChar(' '));
        QVERIFY(step.stop);
        QVERIFY(step.insert.isEmpty());
        step = Dictation::process(QStringLiteral("beende, Transkript"), QChar(' '));
        QVERIFY(step.stop);
        // Only at the end: in the middle it is dictated text.
        step = Dictation::process(QStringLiteral("Er sagte beende Transkript nicht."), QChar(' '));
        QVERIFY(!step.stop);
        // What Whisper "hears" in silence is dropped.
        QVERIFY(Dictation::process(QStringLiteral("Untertitelung des ZDF, 2020"), QChar(' ')).insert.isEmpty());
        QVERIFY(Dictation::process(QStringLiteral("Vielen Dank fürs Zuschauen!"), QChar(' ')).insert.isEmpty());
        QVERIFY(!Dictation::process(QStringLiteral("Vielen Dank für die schnelle Antwort."), QChar(' ')).insert.isEmpty());
    }

    // Dictates like SpeechPlugin::dictate: sentence by sentence, commands between them.
    static void dictateInto(QString &doc, DictationWriter &writer, const QString &utterance)
    {
        const auto apply = [&](const DictationEdit &edit) { doc = doc.left(doc.size() - edit.remove) + edit.insert; };
        QStringList pending;
        const auto flush = [&] {
            if (!pending.isEmpty())
                apply(writer.write(pending.join(QLatin1Char(' ')), doc));
            pending.clear();
        };
        for (const QString &sentence : Dictation::sentences(utterance)) {
            const DictationCommand command = Dictation::command(sentence);
            if (command == DictationCommand::None) {
                pending << sentence;
                continue;
            }
            flush();
            apply(writer.command(command, doc));
        }
        flush();
    }

    void dictationCommands()
    {
        // Wanted for dictation: line breaks, paragraphs, quotes, lists.
        QCOMPARE(int(Dictation::command(QStringLiteral("Neue Zeilen."))), int(DictationCommand::NewLine)); // as Whisper heard it
        QCOMPARE(int(Dictation::command(QStringLiteral("Zeilen und Bruch."))), int(DictationCommand::NewLine));
        QCOMPARE(int(Dictation::command(QStringLiteral("Zeilenumbruch"))), int(DictationCommand::NewLine));
        QCOMPARE(int(Dictation::command(QStringLiteral("Neuer Absatz."))), int(DictationCommand::Paragraph));
        QCOMPARE(int(Dictation::command(QStringLiteral("Zitat Ende."))), int(DictationCommand::QuoteEnd));
        QCOMPARE(int(Dictation::command(QStringLiteral("Auflistung beenden"))), int(DictationCommand::ListEnd));
        QCOMPARE(int(Dictation::command(QStringLiteral("Heute ist schön."))), int(DictationCommand::None));

        DictationWriter plain;
        QString doc = QStringLiteral("Hallo.");
        dictateInto(doc, plain, QStringLiteral("Heute ist schön. Neue Zeile. Morgen regnet es. Neuer Absatz. Ende."));
        QCOMPARE(doc, QStringLiteral("Hallo. Heute ist schön.\nMorgen regnet es.\n\nEnde."));
        // A quote in plain text: quotation marks.
        doc = QStringLiteral("Er sagte:");
        dictateInto(doc, plain, QStringLiteral("Zitat. Ich komme morgen. Zitat Ende."));
        QCOMPARE(doc, QString::fromUtf8("Er sagte: „Ich komme morgen.“"));

        // Markdown: a quote block, a list with one item per sentence.
        DictationWriter md;
        md.setMarkdown(true);
        doc = QStringLiteral("Einleitung.");
        dictateInto(doc, md, QStringLiteral("Zitat."));
        dictateInto(doc, md, QStringLiteral("Sein oder nicht sein. Neue Zeile. Das ist die Frage."));
        dictateInto(doc, md, QStringLiteral("Zitat beenden."));
        dictateInto(doc, md, QStringLiteral("Weiter."));
        QCOMPARE(doc, QStringLiteral("Einleitung.\n\n> Sein oder nicht sein.\n> Das ist die Frage.\n\nWeiter."));
        doc = QStringLiteral("Einkauf:");
        dictateInto(doc, md, QStringLiteral("Auflistung."));
        dictateInto(doc, md, QStringLiteral("Milch. Brot und Butter."));
        dictateInto(doc, md, QStringLiteral("drei Äpfel."));
        dictateInto(doc, md, QStringLiteral("Auflistung Ende."));
        dictateInto(doc, md, QStringLiteral("Fertig."));
        QCOMPARE(doc, QStringLiteral("Einkauf:\n\n- Milch\n- Brot und Butter\n- Drei Äpfel\n\nFertig."));
        QVERIFY(!md.inList() && !md.inQuote());
        // Ended at once: no empty item is left.
        doc = QStringLiteral("A\n");
        dictateInto(doc, md, QStringLiteral("Auflistung. Auflistung beenden."));
        QCOMPARE(doc, QStringLiteral("A\n"));

        // Removing the last sentence, word, item, period.
        const auto removed = [](const QString &before, TextUnit unit) {
            const DictationEdit edit = Dictation::removeLast(before, unit);
            return before.left(before.size() - edit.remove) + edit.insert;
        };
        QCOMPARE(removed(QStringLiteral("Heute ist schön. Morgen regnet es."), TextUnit::Sentence), QStringLiteral("Heute ist schön."));
        QCOMPARE(removed(QStringLiteral("Nur ein Satz."), TextUnit::Sentence), QString());
        QCOMPARE(removed(QStringLiteral("A\n- Milch\n- Brot."), TextUnit::Sentence), QStringLiteral("A\n- Milch\n- "));
        QCOMPARE(removed(QStringLiteral("Heute ist schön."), TextUnit::Word), QStringLiteral("Heute ist."));
        QCOMPARE(removed(QStringLiteral("A\n- Milch\n- Brot"), TextUnit::Point), QStringLiteral("A\n- Milch"));
        QCOMPARE(removed(QStringLiteral("Heute ist schön."), TextUnit::Point), QStringLiteral("Heute ist schön"));
        QCOMPARE(removed(QStringLiteral("Eins\nZwei"), TextUnit::Line), QStringLiteral("Eins\n"));
        QCOMPARE(removed(QStringLiteral("Eins\n\nZwei drei."), TextUnit::Paragraph), QStringLiteral("Eins\n\n"));

        // The commands for it, in both modes.
        using Kind = VoiceCommand::Kind;
        VoiceCommand c = VoiceCommands::textEdit(QStringLiteral("Lösch in den letzten Satz.")); // as Whisper heard it
        QCOMPARE(int(c.kind), int(Kind::DeleteLast));
        QCOMPARE(c.unit, int(TextUnit::Sentence));
        QCOMPARE(VoiceCommands::textEdit(QStringLiteral("Streiche den letzten Punkt")).unit, int(TextUnit::Point));
        QCOMPARE(VoiceCommands::textEdit(QStringLiteral("Lösche das letzte Wort")).unit, int(TextUnit::Word));
        QCOMPARE(VoiceCommands::textEdit(QStringLiteral("Delete the last sentence")).unit, int(TextUnit::Sentence));
        c = VoiceCommands::textEdit(QString::fromUtf8("Schreibe „schönes“ kursiv."));
        QCOMPARE(int(c.kind), int(Kind::Emphasis));
        QCOMPARE(c.text, QString::fromUtf8("schönes"));
        QCOMPARE(c.type, QStringLiteral("italic"));
        QCOMPARE(VoiceCommands::textEdit(QStringLiteral("Mache das Wort Wetter fett")).type, QStringLiteral("bold"));
        QCOMPARE(VoiceCommands::textEdit(QStringLiteral("Mache das Wort Wetter fett")).text, QStringLiteral("Wetter"));
        c = VoiceCommands::textEdit(QString::fromUtf8("Unterstreiche schönes"));
        QCOMPARE(c.type, QStringLiteral("underline"));
        c = VoiceCommands::textEdit(QString::fromUtf8("Streiche schönes durch."));
        QCOMPARE(c.type, QStringLiteral("strike"));
        QCOMPARE(c.text, QString::fromUtf8("schönes"));
        QCOMPARE(int(VoiceCommands::textEdit(QStringLiteral("Heute ist schönes Wetter.")).kind), int(Kind::None));
        // Word order and polite words.
        QCOMPARE(VoiceCommands::textEdit(QStringLiteral("Letzten Satz löschen.")).unit, int(TextUnit::Sentence));
        QCOMPARE(int(VoiceCommands::textEdit(QStringLiteral("Letzten Satz bitte löschen")).kind), int(Kind::DeleteLast));
        QCOMPARE(VoiceCommands::textEdit(QStringLiteral("Den letzten Punkt endlich streichen")).unit, int(TextUnit::Point));
        QCOMPARE(VoiceCommands::textEdit(QStringLiteral("Kannst du bitte das letzte Wort löschen?")).unit, int(TextUnit::Word));
        QCOMPARE(VoiceCommands::textEdit(QStringLiteral("Lösche bitte mal den letzten Absatz")).unit, int(TextUnit::Paragraph));
        c = VoiceCommands::textEdit(QString::fromUtf8("Schreibe bitte schönes fett"));
        QCOMPARE(c.text, QString::fromUtf8("schönes"));
        c = VoiceCommands::textEdit(QString::fromUtf8("Schreibe endlich fett")); // the word itself
        QCOMPARE(c.text, QStringLiteral("endlich"));
        c = VoiceCommands::textEdit(QString::fromUtf8("Schönes bitte kursiv machen."));
        QCOMPARE(c.type, QStringLiteral("italic"));
        QCOMPARE(c.text, QString::fromUtf8("Schönes"));
        c = VoiceCommands::textEdit(QString::fromUtf8("Das Wort Wetter unterstreichen"));
        QCOMPARE(c.type, QStringLiteral("underline"));
        QCOMPARE(c.text, QStringLiteral("Wetter"));
        QCOMPARE(VoiceCommands::withoutPoliteness(QStringLiteral("Könntest du jetzt bitte einfach speichern, danke!")),
                 QStringLiteral("speichern"));
        QCOMPARE(Snippets::emphasis(QStringLiteral("markdown"), QStringLiteral("bold"), QStringLiteral("x")), QStringLiteral("**x**"));
        QCOMPARE(Snippets::emphasis(QStringLiteral("html"), QStringLiteral("strike"), QStringLiteral("x")), QStringLiteral("<s>x</s>"));
        QVERIFY(Snippets::emphasis(QString(), QStringLiteral("bold"), QStringLiteral("x")).isEmpty());
    }

    void voiceCommandGrammar()
    {
        using Kind = VoiceCommand::Kind;
        const std::vector<MenuCommand> menu{
            {QStringLiteral("save"), QStringLiteral("Datei › Speichern")},
            {QStringLiteral("saveAs"), QStringLiteral("Datei › Speichern unter...")},
            {QStringLiteral("find"), QStringLiteral("Suchen › Suchen...")},
            {QStringLiteral("selectAll"), QStringLiteral("Bearbeiten › Alles auswählen")},
            {QStringLiteral("wordWrap"), QStringLiteral("Ansicht › Zeilenumbruch"), true, true, false},
            {QStringLiteral("closeAll"), QStringLiteral("Datei › Alle schließen")},
            {QStringLiteral("bookmarksClear"), QStringLiteral("Lesezeichen › Alle schließen")},
        };
        VoiceCommand c = VoiceCommands::parse(QStringLiteral("Suche nach dem Wort „Error“."), menu);
        QCOMPARE(int(c.kind), int(Kind::Find));
        QCOMPARE(c.text, QStringLiteral("Error"));
        QVERIFY(c.wholeWord);
        c = VoiceCommands::parse(QStringLiteral("Suche nach Timeout"), menu);
        QCOMPARE(int(c.kind), int(Kind::Find));
        QCOMPARE(c.text, QStringLiteral("Timeout"));
        QVERIFY(!c.wholeWord);
        c = VoiceCommands::parse(QStringLiteral("Zähle das Wort Error."), menu);
        QCOMPARE(int(c.kind), int(Kind::Count));
        QCOMPARE(c.text, QStringLiteral("Error"));
        c = VoiceCommands::parse(QStringLiteral("Wie oft kommt das Wort Warning vor?"), menu);
        QCOMPARE(int(c.kind), int(Kind::Count));
        QCOMPARE(c.text, QStringLiteral("Warning"));
        c = VoiceCommands::parse(QStringLiteral("Count the word error"), menu);
        QCOMPARE(int(c.kind), int(Kind::Count));
        QCOMPARE(c.text, QStringLiteral("error"));

        c = VoiceCommands::parse(QStringLiteral("Füge die Überschrift Offene Todos hinzu."), menu);
        QCOMPARE(int(c.kind), int(Kind::Heading));
        QCOMPARE(c.text, QStringLiteral("Offene Todos"));
        QCOMPARE(c.level, 1);
        c = VoiceCommands::parse(QStringLiteral("Füge eine zweite Überschrift Installation ein"), menu);
        QCOMPARE(int(c.kind), int(Kind::Heading));
        QCOMPARE(c.level, 2);
        QCOMPARE(c.text, QStringLiteral("Installation"));
        c = VoiceCommands::parse(QStringLiteral("Überschrift Ebene 3: Details"), menu);
        QCOMPARE(c.level, 3);
        QCOMPARE(c.text, QStringLiteral("Details"));
        c = VoiceCommands::parse(QStringLiteral("Add a heading Open issues"), menu);
        QCOMPARE(int(c.kind), int(Kind::Heading));
        QCOMPARE(c.text, QStringLiteral("Open issues"));

        c = VoiceCommands::parse(QStringLiteral("Füge eine Property Count mit Getter und Setter ein."), menu);
        QCOMPARE(int(c.kind), int(Kind::Property));
        QCOMPARE(c.text, QStringLiteral("Count"));
        QVERIFY(c.getter && c.setter);
        c = VoiceCommands::parse(QStringLiteral("Füge eine Eigenschaft Name vom Typ String nur mit Getter hinzu"), menu);
        QCOMPARE(int(c.kind), int(Kind::Property));
        QCOMPARE(c.text, QStringLiteral("Name"));
        QCOMPARE(c.type, QStringLiteral("String"));
        QVERIFY(c.getter && !c.setter);
        c = VoiceCommands::parse(QStringLiteral("Add a property max count without setter"), menu);
        QCOMPARE(c.text, QStringLiteral("max count"));
        QVERIFY(c.getter && !c.setter);

        // Menu commands: by name, path, close words, switches, ambiguous names.
        c = VoiceCommands::parse(QStringLiteral("Speichern."), menu);
        QCOMPARE(int(c.kind), int(Kind::Run));
        QCOMPARE(c.commandId, QStringLiteral("save"));
        c = VoiceCommands::parse(QStringLiteral("Speichern unter"), menu);
        QCOMPARE(c.commandId, QStringLiteral("saveAs"));
        c = VoiceCommands::parse(QStringLiteral("Suchen"), menu); // the dialog, not a search for ""
        QCOMPARE(c.commandId, QStringLiteral("find"));
        c = VoiceCommands::parse(QStringLiteral("Alles auswählen"), menu);
        QCOMPARE(c.commandId, QStringLiteral("selectAll"));
        c = VoiceCommands::parse(QStringLiteral("Alles auswähle"), menu); // misheard
        QCOMPARE(c.commandId, QStringLiteral("selectAll"));
        c = VoiceCommands::parse(QStringLiteral("Führe Speichern aus"), menu);
        QCOMPARE(c.commandId, QStringLiteral("save"));
        c = VoiceCommands::parse(QStringLiteral("Zeilenumbruch an"), menu);
        QCOMPARE(int(c.kind), int(Kind::Run));
        QCOMPARE(c.commandId, QStringLiteral("wordWrap"));
        c = VoiceCommands::parse(QStringLiteral("Zeilenumbruch aus"), menu);
        QCOMPARE(int(c.kind), int(Kind::AlreadyDone));
        c = VoiceCommands::parse(QStringLiteral("Alle schließen"), menu);
        QCOMPARE(int(c.kind), int(Kind::Ambiguous));
        QCOMPARE(c.candidates.size(), 2);
        c = VoiceCommands::parse(QStringLiteral("Datei alle schließen"), menu);
        QCOMPARE(c.commandId, QStringLiteral("closeAll"));

        // Several in a row; a heading with a comma stays one command.
        const std::vector<MenuCommand> edit{
            {QStringLiteral("cut"), QStringLiteral("Bearbeiten › Ausschneiden")},
            {QStringLiteral("paste"), QStringLiteral("Bearbeiten › Einfügen")},
            {QStringLiteral("new"), QStringLiteral("Datei › Neu")}, // as w+'s German menu says it
            {QStringLiteral("selectAll"), QStringLiteral("Bearbeiten › Alles markieren")},
        };
        c = VoiceCommands::parse(QStringLiteral("Wort markieren, Ausschneiden, Neues Dokument, Einfügen."), edit);
        QCOMPARE(int(c.kind), int(Kind::Sequence));
        QCOMPARE(c.steps.size(), size_t(4));
        QCOMPARE(int(c.steps[0].kind), int(Kind::SelectWord));
        QCOMPARE(c.steps[1].commandId, QStringLiteral("cut"));
        QCOMPARE(c.steps[2].commandId, QStringLiteral("new")); // "Neues Dokument" is "Neu"
        QCOMPARE(c.steps[3].commandId, QStringLiteral("paste"));
        c = VoiceCommands::parse(QStringLiteral("Zeile markieren und dann ausschneiden"), edit);
        QCOMPARE(int(c.kind), int(Kind::Sequence));
        QCOMPARE(int(c.steps[0].kind), int(Kind::SelectLine));
        QCOMPARE(c.steps[1].commandId, QStringLiteral("cut"));
        c = VoiceCommands::parse(QStringLiteral("Füge die Überschrift Hallo, Welt hinzu"), edit);
        QCOMPARE(int(c.kind), int(Kind::Heading));
        QCOMPARE(c.text, QStringLiteral("Hallo, Welt"));
        c = VoiceCommands::parse(QStringLiteral("Markiere das Wort Error"), edit);
        QCOMPARE(int(c.kind), int(Kind::Find));
        QCOMPARE(c.text, QStringLiteral("Error"));
        QCOMPARE(int(VoiceCommands::parse(QStringLiteral("Wort markieren"), edit).kind), int(Kind::SelectWord));
        QCOMPARE(VoiceCommands::parse(QStringLiteral("Alles auswählen"), edit).commandId, QStringLiteral("selectAll"));
        QCOMPARE(VoiceCommands::parse(QStringLiteral("Neue Datei"), edit).commandId, QStringLiteral("new"));
        // Words around the command (as said: "Auswahl kopieren").
        const std::vector<MenuCommand> copy{{QStringLiteral("copy"), QStringLiteral("Bearbeiten › Kopieren")},
                                            {QStringLiteral("save"), QStringLiteral("Datei › Speichern")}};
        QCOMPARE(VoiceCommands::parse(QStringLiteral("Auswahl kopieren."), copy).commandId, QStringLiteral("copy"));
        QCOMPARE(VoiceCommands::parse(QStringLiteral("Kopiere die Auswahl"), copy).commandId, QStringLiteral("copy"));
        QCOMPARE(VoiceCommands::parse(QStringLiteral("Bitte speichern"), copy).commandId, QStringLiteral("save"));
        QCOMPARE(VoiceCommands::parse(QStringLiteral("Copy the selection"), {{QStringLiteral("copy"), QStringLiteral("Edit › Copy")}})
                     .commandId,
                 QStringLiteral("copy"));
        QVERIFY(VoiceCommands::commandVocabulary(QStringLiteral("de")).contains(QStringLiteral("Kopieren")));
        QVERIFY(VoiceCommands::commandVocabulary(QStringLiteral("en")).contains(QStringLiteral("Paste")));
        QVERIFY(VoiceCommands::commandVocabulary(QStringLiteral("de")).size() < 220); // Whisper's prompt is cut there

        QCOMPARE(int(VoiceCommands::parse(QStringLiteral("Diktat starten."), menu).kind), int(Kind::StartDictation));
        // What was said and what Whisper heard: "Diktat" as "Zitat".
        for (const char *said : {"Beginne Zitat.", "Beginnet Zitat.", "Beginnend Zitat.", "Diktieren.", "Starte Diktat",
                                 "Beginne Diktat", "Diktat beginnen", "Start dictation"})
            QVERIFY2(VoiceCommands::parse(QString::fromUtf8(said), menu).kind == Kind::StartDictation, said);
        QCOMPARE(int(VoiceCommands::parse(QStringLiteral("Starten."), menu).kind), int(Kind::None));
        QCOMPARE(VoiceCommands::parse(QString::fromUtf8("Dokument schließen."),
                                      {{QStringLiteral("close"), QString::fromUtf8("Datei › Schließen")}})
                     .commandId,
                 QStringLiteral("close"));

        // "Setze Kodierung auf UTF-8", "Stelle Sprache auf Zeh Plus Plus".
        const std::vector<MenuCommand> submenus{
            {QStringLiteral("interpret:utf-8"), QStringLiteral("Codierung › UTF-8"), true, true, false},
            {QStringLiteral("interpret:utf-8-bom"), QStringLiteral("Codierung › UTF-8 BOM"), true, true, false},
            {QStringLiteral("interpret:windows-1252"), QString::fromUtf8("Codierung › Windows-1252 (Westeuropäisch)"), true, true, true},
            {QStringLiteral("convert:utf-8"), QStringLiteral("Codierung › Konvertieren in › UTF-8")},
            {QStringLiteral("format:c"), QStringLiteral("Sprache › C"), true, true, false},
            {QStringLiteral("format:cpp"), QStringLiteral("Sprache › C++"), true, true, false},
            {QStringLiteral("format:csharp"), QStringLiteral("Sprache › C#"), true, true, false},
            {QStringLiteral("format:batch"), QStringLiteral("Sprache › Batch"), true, true, false},
            {QStringLiteral("format:javascript"), QStringLiteral("Sprache › JavaScript"), true, true, false},
            {QStringLiteral("format:json"), QStringLiteral("Sprache › JSON"), true, true, false},
        };
        const auto setTo = [&](const char *said) { return VoiceCommands::parse(QString::fromUtf8(said), submenus).commandId; };
        QCOMPARE(setTo("Stelle Kodierung auf UTF-8."), QStringLiteral("interpret:utf-8"));
        QCOMPARE(setTo("Setze die Codierung auf UTF-8 mit BOM"), QStringLiteral("interpret:utf-8-bom"));
        QCOMPARE(setTo("Konvertiere nach UTF-8"), QStringLiteral("convert:utf-8"));
        QCOMPARE(setTo("Wandle die Datei in UTF-8 um"), QStringLiteral("convert:utf-8"));
        QCOMPARE(int(VoiceCommands::parse(QStringLiteral("Setze Kodierung auf Windows 1252"), submenus).kind), int(Kind::AlreadyDone));
        QCOMPARE(setTo("Setze Sprache auf C++."), QStringLiteral("format:cpp"));
        QCOMPARE(setTo("Stelle Sprache auf Zeh Plus Plus"), QStringLiteral("format:cpp"));
        QCOMPARE(setTo("Stelle die Sprache auf C Sharp"), QStringLiteral("format:csharp"));
        QCOMPARE(setTo("Setze Sprache auf Zeh Scharp"), QStringLiteral("format:csharp"));
        QCOMPARE(setTo("Setze Sprache auf C"), QStringLiteral("format:c"));
        QCOMPARE(setTo("Stelle Sprache auf Bätsch"), QStringLiteral("format:batch"));
        QCOMPARE(setTo("Setze das Format auf Java Script"), QStringLiteral("format:javascript"));
        QCOMPARE(setTo("Sprache Jason"), QStringLiteral("format:json"));
        QCOMPARE(setTo("Set the language to C sharp"), QStringLiteral("format:csharp"));
        QCOMPARE(setTo("Set encoding to UTF-8"), QStringLiteral("interpret:utf-8"));
        QCOMPARE(int(VoiceCommands::parse(QStringLiteral("Setze Sprache auf Klingonisch"), submenus).kind), int(Kind::None));
        std::vector<MenuCommand> withMarkdown = submenus;
        withMarkdown.push_back({QStringLiteral("format:markdown"), QStringLiteral("Sprache › Markdown"), true, true, false});
        QCOMPARE(VoiceCommands::parse(QStringLiteral("Letze Sprache auf Markdown."), withMarkdown).commandId, // as Whisper heard it
                 QStringLiteral("format:markdown"));
        QCOMPARE(VoiceCommands::parse(QStringLiteral("Kannst du bitte die Sprache auf Markdown setzen?"), withMarkdown).commandId,
                 QStringLiteral("format:markdown"));
        QCOMPARE(VoiceCommands::parse(QStringLiteral("Sprache endlich auf Markdown stellen"), withMarkdown).commandId,
                 QStringLiteral("format:markdown"));

        // The dialog in front: buttons, check boxes, tabs, fields by their labels.
        using Type = DialogControl::Type;
        const std::vector<DialogControl> dialog{
            {Type::Button, QStringLiteral("Neue API")},
            {Type::Button, QStringLiteral("OK")},
            {Type::Button, QStringLiteral("Abbrechen")},
            {Type::CheckBox, QStringLiteral("Zeilenumbruch"), true, true},
            {Type::Tab, QStringLiteral("Allgemein")},
            {Type::Tab, QStringLiteral("Authentifizierung")},
            {Type::Field, QStringLiteral("Name")},
            {Type::Button, QStringLiteral("Löschen"), false},
        };
        const auto control = [&](const char *said) { return VoiceCommands::findControl(QString::fromUtf8(said), dialog); };
        QCOMPARE(control("Neue API.").control, 0);
        QCOMPARE(control("Neue AP.").control, 0); // misheard
        QCOMPARE(control("Klicke auf Neue API").control, 0);
        QCOMPARE(control("Okay.").control, 1);
        QCOMPARE(control("Abbrechen").control, 2);
        QCOMPARE(int(control("Zeilenumbruch an").kind), int(Kind::AlreadyDone));
        QCOMPARE(control("Zeilenumbruch aus").control, 3);
        QCOMPARE(control("Zeilenumbruch aus").state, 0);
        QCOMPARE(control("Deaktiviere Zeilenumbruch").state, 0);
        QCOMPARE(control("Reiter Authentifizierung").control, 5);
        QCOMPARE(control("Allgemein").control, 4);
        QCOMPARE(control("Feld Name").control, 6);
        QCOMPARE(int(control("Löschen").kind), int(Kind::None)); // disabled
        QCOMPARE(int(control("Neuer mit Schwestern").kind), int(Kind::None));
        QCOMPARE(int(VoiceCommands::findControl(QStringLiteral("OK"), {}).kind), int(Kind::None));
        QCOMPARE(VoiceCommands::spokenName(QStringLiteral("C++")), VoiceCommands::spokenName(QStringLiteral("Zeh plus plus")));
        QCOMPARE(int(VoiceCommands::parse(QStringLiteral("Befehle beenden"), menu).kind), int(Kind::StopListening));
        QCOMPARE(int(VoiceCommands::parse(QStringLiteral("Neuer Absatz"), menu).kind), int(Kind::NewLine));
        QCOMPARE(int(VoiceCommands::parse(QStringLiteral("Das Wetter ist schön heute"), menu).kind), int(Kind::None));
        QCOMPARE(int(VoiceCommands::parse(QStringLiteral("Untertitelung des ZDF, 2020"), menu).kind), int(Kind::None));
    }

    void ownCommandFiles()
    {
        // The user's commands in JSON: one of "command", "do", "insert"; placeholders
        // the action uses must be in every phrase; mistakes are reported, the rest is kept.
        QStringList problems;
        std::vector<CustomCommand> commands = CustomCommands::parse(R"({"commands": [
            {"say": ["Feierabend", "Schluss für heute"], "do": ["Alles speichern", "Alle schließen"]},
            {"say": "Sichern", "command": "save"},
            {"say": "Signatur", "insert": "Viele Grüße\nPatrick", "dictation": true},
            {"say": ["Ticket {nummer}"], "insert": "JIRA-{nummer}", "language": "de"},
            {"say": "Suche Ticket {nummer}", "do": "Suche nach JIRA-{nummer}"},
            {"say": "Kaputt", "insert": "x", "command": "save"},
            {"say": ["Offen {a}", "Auf"], "insert": "{a}"},
            {"say": "{a}", "insert": "{a}"},
            {"say": "Tippfehler", "insrt": "x"},
            {"insert": "ohne Satz"}
        ]})",
                                                                    QStringLiteral("mine.json"), &problems);
        QCOMPARE(int(commands.size()), 5);
        QCOMPARE(int(commands[0].action), int(CustomCommand::Action::Steps));
        QCOMPARE(commands[0].phrases, (QStringList{"Feierabend", QString::fromUtf8("Schluss für heute")}));
        QCOMPARE(int(commands[1].action), int(CustomCommand::Action::Command));
        QVERIFY(commands[2].dictation);
        QCOMPARE(commands[3].language, QStringLiteral("de"));
        QCOMPARE(problems.size(), 6);
        QVERIFY2(problems[0].startsWith("mine.json: \"Kaputt\" needs exactly one"), qPrintable(problems[0]));
        QVERIFY(problems[1].contains("\"Auf\" has no {a}"));
        QVERIFY(problems[2].contains("\"{a}\" has no words of its own"));
        QVERIFY(problems[3].contains("unknown key \"insrt\""));
        QVERIFY(problems[4].contains("\"Tippfehler\" needs exactly one")); // the typo leaves it without an action
        QVERIFY(problems[5].contains("command 10 has no \"say\""));
        problems.clear();
        QVERIFY(CustomCommands::parse("{nope", QStringLiteral("bad.json"), &problems).empty());
        QVERIFY(problems.value(0).startsWith("bad.json: not valid JSON"));
        // A single command or an array of them.
        QCOMPARE(int(CustomCommands::parse(R"({"say": "A b", "insert": "x"})", {}, nullptr).size()), 1);
        QCOMPARE(int(CustomCommands::parse(R"([{"say": "A b", "insert": "x"}, {"say": "C d", "insert": "y"}])", {}, nullptr).size()), 2);

        // From a folder, by file name; a missing folder is no problem.
        QTemporaryDir folder;
        QFile file(folder.filePath("b.json"));
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write(R"({"say": "Zweite Datei", "insert": "b"})");
        file.close();
        QFile first(folder.filePath("a.json"));
        QVERIFY(first.open(QIODevice::WriteOnly));
        first.write(R"({"say": "Erste Datei", "insert": "a"})");
        first.close();
        problems.clear();
        const std::vector<CustomCommand> loaded = CustomCommands::load(folder.path(), &problems);
        QCOMPARE(int(loaded.size()), 2);
        QCOMPARE(loaded[0].file, QStringLiteral("a.json"));
        QVERIFY(problems.isEmpty());
        QVERIFY(CustomCommands::load(folder.filePath("missing"), &problems).empty());
        QVERIFY(problems.isEmpty());
        // The example in the README's folder has no mistakes.
        QCOMPARE(int(CustomCommands::load(QStringLiteral(SPEECH_TEST_DATA "/../../examples"), &problems).size()), 6);
        QVERIFY2(problems.isEmpty(), qPrintable(problems.join('\n')));
    }

    void ownCommandsAreSpoken()
    {
        using Kind = VoiceCommand::Kind;
        const std::vector<MenuCommand> menu{
            {QStringLiteral("save"), QStringLiteral("Datei › Speichern")},
            {QStringLiteral("saveAll"), QStringLiteral("Datei › Alles speichern")},
            {QStringLiteral("closeAll"), QStringLiteral("Datei › Alle schließen")},
            {QStringLiteral("copy"), QStringLiteral("Bearbeiten › Kopieren")},
        };
        std::vector<CustomCommand> custom = CustomCommands::parse(R"({"commands": [
            {"say": ["Feierabend", "Schluss für heute"], "do": ["Alles speichern", "Alle schließen"]},
            {"say": "Sichern", "command": "save"},
            {"say": "Kopieren", "insert": "mine wins"},
            {"say": "Ticket {nummer}", "insert": "JIRA-{nummer}"},
            {"say": "Suche Ticket {nummer}", "do": "Suche nach JIRA-{nummer}"},
            {"say": "Englisch only", "insert": "en", "language": "en"},
            {"say": "Blubbern", "do": ["Speichern", "Hüpfen"]},
            {"say": "Mach {was} mit {wem}", "insert": "{was}/{wem}"}
        ]})",
                                                                  {}, nullptr);
        QCOMPARE(int(custom.size()), 8);
        // A plugin's command (1.47).
        CustomCommand shout;
        shout.action = CustomCommand::Action::Plugin;
        shout.phrases = QStringList{"Rufe {text}"};
        shout.command = QStringLiteral("shout");
        shout.provider = 0;
        custom.push_back(shout);
        const QString de = QStringLiteral("de");

        VoiceCommand c = VoiceCommands::parse(QStringLiteral("Feierabend."), menu, custom, de);
        QCOMPARE(int(c.kind), int(Kind::Sequence));
        QCOMPARE(int(c.steps.size()), 2);
        QCOMPARE(c.steps[0].commandId, QStringLiteral("saveAll"));
        QCOMPARE(c.steps[1].commandId, QStringLiteral("closeAll"));
        // Another phrase, misheard a little, polite.
        c = VoiceCommands::parse(QString::fromUtf8("Bitte Schluss für heute!"), menu, custom, de);
        QCOMPARE(int(c.kind), int(Kind::Sequence));
        c = VoiceCommands::parse(QStringLiteral("Feierabent"), menu, custom, de);
        QCOMPARE(int(c.kind), int(Kind::Sequence));
        // A command by its id.
        c = VoiceCommands::parse(QStringLiteral("Sichern"), menu, custom, de);
        QCOMPARE(int(c.kind), int(Kind::Run));
        QCOMPARE(c.commandId, QStringLiteral("save"));
        // The user's words win over the menu.
        c = VoiceCommands::parse(QStringLiteral("Kopieren"), menu, custom, de);
        QCOMPARE(int(c.kind), int(Kind::Insert));
        QCOMPARE(c.text, QStringLiteral("mine wins"));
        QCOMPARE(VoiceCommands::parse(QStringLiteral("Kopieren"), menu).commandId, QStringLiteral("copy"));
        // Placeholders take the words said, without Whisper's punctuation.
        c = VoiceCommands::parse(QStringLiteral("Ticket 4711."), menu, custom, de);
        QCOMPARE(int(c.kind), int(Kind::Insert));
        QCOMPARE(c.text, QStringLiteral("JIRA-4711"));
        c = VoiceCommands::parse(QStringLiteral("Mach Kaffee mit Milch"), menu, custom, de);
        QCOMPARE(c.text, QStringLiteral("Kaffee/Milch"));
        // Steps with a placeholder are parsed like spoken commands.
        c = VoiceCommands::parse(QStringLiteral("Suche Ticket 12"), menu, custom, de);
        QCOMPARE(int(c.kind), int(Kind::Sequence));
        QCOMPARE(int(c.steps.size()), 1);
        QCOMPARE(int(c.steps[0].kind), int(Kind::Find));
        QCOMPARE(c.steps[0].text, QStringLiteral("JIRA-12"));
        // A step that is not understood names its words.
        c = VoiceCommands::parse(QStringLiteral("Blubbern"), menu, custom, de);
        QCOMPARE(int(c.steps[1].kind), int(Kind::None));
        QCOMPARE(c.steps[1].text, QString::fromUtf8("Hüpfen"));
        // Only for English.
        QCOMPARE(int(VoiceCommands::parse(QStringLiteral("Englisch only"), menu, custom, de).kind), int(Kind::None));
        QCOMPARE(int(VoiceCommands::parse(QStringLiteral("Englisch only"), menu, custom, QStringLiteral("en")).kind), int(Kind::Insert));
        // In a row with other commands.
        c = VoiceCommands::parse(QStringLiteral("Ticket 5, Speichern"), menu, custom, de);
        QCOMPARE(int(c.kind), int(Kind::Sequence));
        QCOMPARE(int(c.steps[0].kind), int(Kind::Insert));
        QCOMPARE(c.steps[1].commandId, QStringLiteral("save"));
        // Another plugin's command, after w+'s own phrases.
        c = VoiceCommands::parse(QStringLiteral("Rufe hallo Welt"), menu, custom, de);
        QCOMPARE(int(c.kind), int(Kind::PluginCommand));
        QCOMPARE(c.commandId, QStringLiteral("shout"));
        QCOMPARE(c.control, 0);
        QCOMPARE(c.values.value("text"), QStringLiteral("hallo Welt"));
        // Nothing else changes without own commands.
        QCOMPARE(int(VoiceCommands::parse(QStringLiteral("Ticket 5"), menu).kind), int(Kind::None));
        // In dictation: matched sentence by sentence.
        const CustomMatch inDictation = CustomCommands::match(QStringLiteral("Ticket 9."), custom, de, false);
        QVERIFY(inDictation.command);
        QCOMPARE(CustomCommands::fillIn(inDictation.command->text, inDictation.values), QStringLiteral("JIRA-9"));
        QVERIFY(!CustomCommands::match(QStringLiteral("Das Ticket ist offen."), custom, de, false).command);
    }

    void snippetsByLanguage()
    {
        QCOMPARE(Snippets::heading(QStringLiteral("markdown"), QStringLiteral("Offene Todos"), 2), QStringLiteral("## Offene Todos"));
        QCOMPARE(Snippets::heading(QStringLiteral("html"), QStringLiteral("A & B"), 1), QStringLiteral("<h1>A &amp; B</h1>"));
        QCOMPARE(Snippets::heading(QString(), QStringLiteral("Notizen"), 1), QStringLiteral("Notizen"));
        QCOMPARE(Snippets::pascalCase(QStringLiteral("max count")), QStringLiteral("MaxCount"));
        QCOMPARE(Snippets::camelCase(QStringLiteral("Max Count")), QStringLiteral("maxCount"));
        QCOMPARE(Snippets::snakeCase(QStringLiteral("MaxCount")), QStringLiteral("max_count"));

        QCOMPARE(Snippets::property(QStringLiteral("csharp"), QStringLiteral("Count"), QString(), true, true),
                 QStringLiteral("public int Count { get; set; }"));
        QCOMPARE(Snippets::property(QStringLiteral("csharp"), QStringLiteral("Name"), QString(), true, false),
                 QStringLiteral("public string Name { get; }"));
        QCOMPARE(Snippets::property(QStringLiteral("java"), QStringLiteral("Count"), QString(), true, true),
                 QStringLiteral("private int count;\n\npublic int getCount() {\n    return count;\n}\n\n"
                                "public void setCount(int count) {\n    this.count = count;\n}"));
        QCOMPARE(Snippets::property(QStringLiteral("cpp"), QStringLiteral("name"), QStringLiteral("text"), true, true),
                 QStringLiteral("const std::string &name() const { return m_name; }\n"
                                "void setName(const std::string &value) { m_name = value; }\nstd::string m_name{};"));
        QCOMPARE(Snippets::property(QStringLiteral("cpp"), QStringLiteral("count"), QString(), true, false),
                 QStringLiteral("int count() const { return m_count; }\nint m_count{};"));
        QCOMPARE(Snippets::property(QStringLiteral("php"), QStringLiteral("Count"), QString(), true, false),
                 QStringLiteral("private int $count;\n\npublic function getCount(): int\n{\n    return $this->count;\n}"));
        QCOMPARE(Snippets::property(QStringLiteral("typescript"), QStringLiteral("count"), QString(), true, true),
                 QStringLiteral("private _count: number = 0;\n\nget count(): number {\n    return this._count;\n}\n\n"
                                "set count(value: number) {\n    this._count = value;\n}"));
        QCOMPARE(Snippets::property(QStringLiteral("python"), QStringLiteral("max count"), QString(), true, false),
                 QStringLiteral("@property\ndef max_count(self):\n    return self._max_count"));
        QVERIFY(Snippets::property(QStringLiteral("markdown"), QStringLiteral("Count"), QString(), true, true).isEmpty());
    }

    void modelsAreListed()
    {
        QVERIFY(Models::find(QStringLiteral("whisper-small")));
        for (const ModelInfo &model : Models::all()) {
            QVERIFY(model.url.startsWith(QLatin1String("https://")));
            QVERIFY(model.size > 0);
        }
    }

    void wavFiles()
    {
        QString error;
        const std::vector<float> jfk = readWav(QStringLiteral(SPEECH_TEST_DATA "/jfk.wav"), &error);
        QVERIFY2(!jfk.empty(), qPrintable(error));
        QVERIFY(jfk.size() > 16000 * 10); // 11 s
        // Written back (the diagnosis recordings) and read again.
        QTemporaryDir dir;
        const QString copy = dir.filePath(QStringLiteral("copy.wav"));
        QVERIFY(writeWav(copy, jfk, &error));
        const std::vector<float> again = readWav(copy, &error);
        QCOMPARE(again.size(), jfk.size());
        for (size_t i = 0; i < jfk.size(); i += 997)
            QVERIFY(std::fabs(again[i] - jfk[i]) < 0.001f);
    }

    // With a model (WPLUS_SPEECH_MODEL=<ggml .bin>): recognizes the recording, cut like from
    // the microphone. Skipped otherwise: models are large and never part of the project.
    void whisperRecognizesARecording()
    {
        const QString model = qEnvironmentVariable("WPLUS_SPEECH_MODEL");
        if (model.isEmpty())
            QSKIP("WPLUS_SPEECH_MODEL is not set");
        const std::vector<float> jfk = readWav(QStringLiteral(SPEECH_TEST_DATA "/jfk.wav"));
        WhisperRecognizer::Options options;
        options.modelFile = model;
        options.language = QStringLiteral("en");
        options.useGpu = false;
        QString error;
        const QString backends = QCoreApplication::applicationDirPath();
        const QStringList devices = WhisperRecognizer::devices(backends);
        QVERIFY2(!devices.isEmpty(), "no ggml backend found next to the test");
        auto recognizer = WhisperRecognizer::create(options, backends, &error);
        QVERIFY2(recognizer, qPrintable(error));
        Segmenter segmenter;
        std::vector<Segmenter::Utterance> utterances;
        segmenter.feed(jfk.data(), jfk.size(), utterances);
        segmenter.flush(utterances);
        QVERIFY(!utterances.empty());
        QString text;
        QElapsedTimer clock;
        clock.start();
        for (const Segmenter::Utterance &u : utterances)
            text += recognizer->recognize(u.samples, text) + QLatin1Char(' ');
        qInfo("%d utterances, %lld ms on %s: %s", int(utterances.size()), clock.elapsed(), qPrintable(recognizer->device()),
              qPrintable(text));
        const QString plain = Dictation::simplified(text);
        QVERIFY2(plain.contains(QLatin1String("ask not what your country can do for you")), qPrintable(text));
        QVERIFY2(text.contains(QLatin1Char(',')) || text.contains(QLatin1Char('.')), "Whisper sets punctuation itself");
    }

    // WPLUS_SPEECH_WAV=<file> (and WPLUS_SPEECH_LANGUAGE, default de) with a model: the file cut
    // like the microphone's sound and recognized, with the short encoder context on and off.
    void whisperOnAFile()
    {
        const QString model = qEnvironmentVariable("WPLUS_SPEECH_MODEL");
        const QString file = qEnvironmentVariable("WPLUS_SPEECH_WAV");
        if (model.isEmpty() || file.isEmpty())
            QSKIP("WPLUS_SPEECH_MODEL and WPLUS_SPEECH_WAV are not set");
        QString error;
        const std::vector<float> audio = readWav(file, &error);
        QVERIFY2(!audio.empty(), qPrintable(error));
        for (const bool shortContext : {false, true}) {
            WhisperRecognizer::Options options;
            options.modelFile = model;
            options.language = qEnvironmentVariable("WPLUS_SPEECH_LANGUAGE", QStringLiteral("de"));
            options.useGpu = false;
            options.flashAttention = 1;
            options.shortContext = shortContext;
            auto recognizer = WhisperRecognizer::create(options, QCoreApplication::applicationDirPath(), &error);
            QVERIFY2(recognizer, qPrintable(error));
            // WPLUS_SPEECH_WHOLE: the file is one utterance already (a recording of the plugin).
            std::vector<Segmenter::Utterance> utterances;
            if (qEnvironmentVariableIsSet("WPLUS_SPEECH_WHOLE")) {
                utterances.push_back({audio, 0});
            } else {
                Segmenter segmenter;
                for (size_t at = 0; at < audio.size(); at += 480)
                    segmenter.feed(audio.data() + at, std::min<size_t>(480, audio.size() - at), utterances);
                segmenter.flush(utterances);
            }
            // WPLUS_SPEECH_PROMPT: the text before, as the plugin gives it.
            QString text = qEnvironmentVariable("WPLUS_SPEECH_PROMPT");
            for (const Segmenter::Utterance &u : utterances) {
                QElapsedTimer clock;
                clock.start();
                const QString part = recognizer->recognize(u.samples, text);
                qInfo("short context %d: %d ms in %lld ms -> \"%s\"", int(shortContext), int(u.samples.size() / 16), clock.elapsed(),
                      qPrintable(part));
                text += QLatin1Char(' ') + part;
            }
        }
    }

    // WPLUS_SPEECH_BENCH=1 with a model: the time of a short and a long utterance with flash
    // attention and the short encoder context on and off.
    void whisperSettingsCompared()
    {
        const QString model = qEnvironmentVariable("WPLUS_SPEECH_MODEL");
        if (model.isEmpty() || !qEnvironmentVariableIsSet("WPLUS_SPEECH_BENCH"))
            QSKIP("WPLUS_SPEECH_MODEL and WPLUS_SPEECH_BENCH are not set");
        const std::vector<float> jfk = readWav(QStringLiteral(SPEECH_TEST_DATA "/jfk.wav"));
        const std::vector<float> start(jfk.begin(), jfk.begin() + 16000 * 3); // "And so my fellow Americans"
        const QString backends = QCoreApplication::applicationDirPath();
        for (const int flash : {0, 1}) {
            for (const bool shortContext : {false, true}) {
                WhisperRecognizer::Options options;
                options.modelFile = model;
                options.language = QStringLiteral("en");
                options.useGpu = false;
                options.flashAttention = flash;
                options.shortContext = shortContext;
                QString error;
                auto recognizer = WhisperRecognizer::create(options, backends, &error);
                QVERIFY2(recognizer, qPrintable(error));
                recognizer->recognize(start, {}); // warm up
                QElapsedTimer clock;
                clock.start();
                const QString shortText = recognizer->recognize(start, {});
                const qint64 shortMs = clock.restart();
                const QString longText = recognizer->recognize(jfk, {});
                qInfo("flash %d, short context %d: 3 s in %lld ms \"%s\"; 11 s in %lld ms \"%s\"", flash, int(shortContext), shortMs,
                      qPrintable(shortText), clock.elapsed(), qPrintable(longText));
            }
        }
    }
};

QTEST_GUILESS_MAIN(TestSpeech)
#include "tst_speech.moc"

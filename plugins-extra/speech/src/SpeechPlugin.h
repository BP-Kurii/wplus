#pragma once

#include "CustomCommands.h"
#include "Dictation.h"
#include "SpeechSession.h"

#include <wplus/PluginApi.h>

#include <QObject>
#include <QPointer>

#include <functional>

class QAction;
class QWidget;
class QNetworkAccessManager;
class QTimer;

namespace speech {

class LevelMeter;

// Voice commands and dictation. Two toolbar buttons that exclude each other:
// the microphone starts voice commands, the other dictation. "Start dictation" switches from
// commands to dictation; "End transcript" (or the button) ends dictation.
class SpeechPlugin : public QObject, public wplus::Plugin
{
    Q_OBJECT
    Q_PLUGIN_METADATA(IID WPLUS_PLUGIN_IID FILE "../speech.json")
    Q_INTERFACES(wplus::Plugin)

public:
    enum class Mode { Off, Commands, Dictation };

    QString id() const override { return QStringLiteral("org.wplus.speech"); }
    QString name() const override { return tr("Speech"); }
    QString description() const override
    {
        return tr("Voice commands and dictation, recognized on this computer (whisper.cpp or Vosk).");
    }
    void initialize(wplus::PluginHost &host) override;
    void shutdown() override;
    wplus::PluginSettingsPage *createSettingsPage(QWidget *parent) override;

private:
    void setMode(Mode mode);
    void startListening();
    void onRecognized(const QString &text, int pauseBeforeMs);
    void command(const QString &text);
    // In a dialog (the API manager, the preferences): its buttons, check boxes, tabs and fields
    // by their labels. False when none fits.
    bool dialogCommand(QWidget *dialog, const QString &text);
    void runVoiceCommand(const struct VoiceCommand &command, const QString &spoken);
    // Selects the word at the caret, or the caret's line with its line ending.
    void selectAtCaret(bool wholeLine);
    void dictate(const QString &text);
    // The text before the caret, for Whisper to continue (style, punctuation, names).
    QString textBeforeCaret(int length) const;
    QChar charBeforeCaret() const;
    // What Whisper continues: the text before the caret in prose (plain text, Markdown); none
    // in code and data, where it led Whisper astray.
    QString dictationPrompt() const;
    // In command mode: the usual command words (VoiceCommands::commandVocabulary).
    QString commandPrompt() const;
    // Inserts lines at the caret: on a line of their own, each with the current line's
    // indentation, the caret after them.
    void insertLines(const QString &lines);
    void insertText(const QString &text);
    // Removes `edit.remove` characters before the caret and inserts `edit.insert` there.
    void applyEdit(const DictationEdit &edit);
    // "Schreibe schönes fett": the last `text` before the caret (else the first after it) in
    // the style of the document's language.
    void emphasize(const QString &text, const QString &style);
    void download(const QString &modelId, std::function<void(bool)> done);
    QString pluginFolder() const;
    void updateButtons();
    // <data>/speech/speech.log: what happened (model, microphone, each utterance and its text),
    // started anew with each w+ session.
    void log(const QString &text);

    wplus::PluginHost *m_host = nullptr;
    QAction *m_commandsAction = nullptr;
    QAction *m_dictationAction = nullptr;
    SpeechSession *m_session = nullptr;
    QNetworkAccessManager *m_network = nullptr;
    Mode m_mode = Mode::Off;
    bool m_downloading = false;
    LevelMeter *m_meter = nullptr; // owned by the status bar
    QTimer *m_meterTimer = nullptr;
    QTimer *m_releaseTimer = nullptr; // frees the model some minutes after the last use
    bool m_logStarted = false;
    DictationWriter m_writer; // quotes and lists of the dictation
    // The user's own commands (<data>/speech/commands, read when listening starts) and, for one
    // utterance, the other plugins' (1.47): their providers by index.
    std::vector<CustomCommand> m_ownCommands;
    std::vector<CustomCommand> m_dictationCommands; // those of them that also work in dictation
    std::vector<wplus::VoiceCommandProvider *> m_providers;

    // Reads the user's commands again; the problems in the files go to the log and the status bar.
    QStringList loadOwnCommands();
    // The recognition language ("de", "en"), or the UI language when it is automatic.
    QString commandLanguage() const;
    // The user's commands and the other plugins' for this utterance.
    std::vector<CustomCommand> customCommands();
    // Text of the user's own command at the caret, with the document's line breaks.
    void insertOwnText(const QString &text);
};

} // namespace speech

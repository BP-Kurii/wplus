#pragma once

#include "core/Macro.h"

#include <QElapsedTimer>
#include <QObject>
#include <QPointer>
#include <QProcess>
#include <QWidget>

#include <functional>
#include <optional>
#include <vector>

class QAction;
class QPlainTextEdit;
class QLabel;
class QToolButton;

namespace wplus {

class EditorView;
class SearchController;

// Output of the programs macros run (Macro > Output): the command, what it writes
// (standard output and errors), how it ended. A double-click on a line with a file and a
// line number ("src/a.cpp:12:5: error", "a.cpp(12): error", Python's File "a.py", line 3)
// opens it there.
class OutputPanel : public QWidget
{
    Q_OBJECT

public:
    explicit OutputPanel(QWidget *parent = nullptr);

    void begin(const QString &commandLine, const QString &folder);
    void append(const QString &text);
    void finish(const QString &summary, bool failed);
    void setRunning(bool running);
    QPlainTextEdit *text() const { return m_text; }
    QString folder() const { return m_folder; }

    struct Location
    {
        QString file;
        int line = 0;   // 1-based
        int column = 0; // 1-based, 0: none
    };
    // A file and line in a line of output; relative paths against `folder`; the file must exist.
    static std::optional<Location> locationIn(const QString &line, const QString &folder);

signals:
    void stopRequested();
    void openRequested(const QString &file, int line, int column);

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    QPlainTextEdit *m_text;
    QToolButton *m_stop;
    QToolButton *m_clear;
    QString m_folder;
};

// Records, plays back and runs macros (Macro menu). Recording takes the keys the
// current editor handles itself (arrows, Home, Backspace ...), typed text, menu commands by
// id and the searches carried out (with their settings); playing sends them again to the
// editor that is current then. Programs run asynchronously (QProcess), their output goes to
// the OutputPanel; the macro continues when one has ended.
class MacroController : public QObject
{
    Q_OBJECT

public:
    struct Host
    {
        std::function<EditorView *()> currentView;
        std::function<QString()> currentFile;                      // empty: unsaved document
        std::function<QString(const QString &)> projectFolder;     // of a file, empty: none
        std::function<bool()> saveAll;                             // false: a save failed
        std::function<QAction *(const QString &)> action;          // a command by id
        std::function<std::vector<QAction *>()> commands;          // the commands to record
        std::function<OutputPanel *()> showOutput;                 // makes and shows the panel
        SearchController *search = nullptr;
    };

    explicit MacroController(Host host, QObject *parent = nullptr);
    ~MacroController() override;

    bool isRecording() const { return m_recording; }
    bool isPlaying() const { return m_playing; }
    void startRecording();
    void stopRecording();
    // The macro recorded last (not saved yet); empty steps: none.
    const std::vector<MacroStep> &recorded() const { return m_recorded; }
    void setRecorded(std::vector<MacroStep> steps) { m_recorded = std::move(steps); }

    // Plays `macro` `times` times; `untilEnd`: until the caret stops moving or reaches the
    // end of the document (at most `times` rounds then). False if it could not start.
    bool play(const Macro &macro, int times = 1, bool untilEnd = false);
    void stop();

    // The values of $(FILE), $(PROJECT_DIR) ... for the current document.
    QHash<QString, QString> variables() const;

signals:
    void recordingChanged(bool recording);
    void playingChanged(bool playing);
    void message(const QString &text, bool error);

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    void record(MacroStep step);
    void runSteps();
    bool runStep(const MacroStep &step); // false: stopped (error, or a program started)
    void startProgram(const MacroStep &step);
    void programFinished(int exitCode, QProcess::ExitStatus status);
    void finish(const QString &error = {});

    Host m_host;
    bool m_recording = false;
    std::vector<MacroStep> m_steps;
    std::vector<MacroStep> m_recorded;
    std::vector<QMetaObject::Connection> m_recordConnections;

    bool m_playing = false;
    Macro m_macro;
    size_t m_index = 0;
    int m_round = 0;
    int m_rounds = 1;
    bool m_untilEnd = false;
    qint64 m_roundStart = -1; // caret and size at the start of the round (until the end)
    qint64 m_roundSize = 0;
    bool m_lastRound = false; // the round started on the last line
    static bool onLastLine(const EditorView *view);
    QPointer<class Document> m_compound; // one undo step for macros without programs
    QPointer<QProcess> m_process;
    QElapsedTimer m_clock;
};

} // namespace wplus

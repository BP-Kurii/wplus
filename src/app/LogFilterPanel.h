#pragma once

#include "core/LogScan.h"

#include <QPointer>
#include <QWidget>

class QCheckBox;
class QLabel;
class QLineEdit;
class QListView;
class QToolButton;

namespace wplus {

class DisplayFilterSet;
class EditorView;
class LogHitModel;
class LogScanRunner;

// View > Log Filter: a part below the editor with only the lines of the chosen levels
// (and text), like klogg. The lines come from a LogScanRunner, shown as they are found,
// continued when data is appended (follow mode) and found again after edits. A click or the
// arrow keys move the editor to the line. The statistics can show the occurrences of
// one group here instead (until that is cleared).
class LogFilterPanel : public QWidget
{
    Q_OBJECT

public:
    explicit LogFilterPanel(EditorView *view, const DisplayFilterSet *filters, QWidget *parent = nullptr);
    ~LogFilterPanel() override;

    EditorView *view() const { return m_view; }
    quint8 levels() const;
    void setLevels(quint8 levels);
    QString text() const;
    void setText(const QString &text);
    // The user's rules (AppSettingsValues::logEntryRules): the first whose file pattern
    // matches the document gives the start of an entry; else automatic. Scans again if changed.
    void setEntryRules(const QStringList &rules);
    LogEntryStart entryStart() const;
    // The entries of one statistics group instead of the filter's lines.
    void showOccurrences(const QString &pattern, std::vector<LogHit> hits, bool complete);
    bool showsOccurrences() const { return !m_occurrencesOf.isEmpty(); }
    void clearOccurrences();
    // For tests and the window: the lines shown, and whether the scan is done.
    const std::vector<LogHit> &hits() const;
    bool isScanning() const;
    qint64 count(LogLevel level) const;
    static constexpr quint8 kDefaultLevels = LogScanOptions::bit(LogLevel::Error) | LogScanOptions::bit(LogLevel::Warning);

signals:
    void jumpRequested(qint64 offset);
    void closeRequested();
    void optionsChanged(); // levels or text (the window remembers them)

private:
    void readOptions();
    void updateLabels();
    void setFilterControlsEnabled(bool on);

    QPointer<EditorView> m_view;
    const DisplayFilterSet *m_filters;
    LogScanRunner *m_runner;
    QCheckBox *m_levelBoxes[kLogLevelCount] = {};
    QLineEdit *m_textEdit;
    QLabel *m_status;
    QToolButton *m_clearOccurrences;
    QListView *m_list;
    LogHitModel *m_model;
    QString m_occurrencesOf; // the group's pattern while its occurrences are shown
    bool m_occurrencesComplete = true;
};

} // namespace wplus

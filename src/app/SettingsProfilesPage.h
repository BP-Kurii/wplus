#pragma once

#include "PreferencesDialog.h"

#include <functional>

class QLabel;
class QListWidget;
class QPushButton;

namespace wplus {

class AppSettings;

// Preferences > Profiles (a page since 2026-12-08, was View > Settings Profiles):
// settings profiles (saved, loaded, deleted) and restore points, the same files the command
// line uses; and the temporary changes of the command line (kept or undone). The buttons act
// at once, not on OK: saving first applies what the other pages show (`beforeSaving`), loading
// and restoring read the settings into every page again (`afterReplacing`), so OK never writes
// the old values back over a loaded profile.
class SettingsProfilesPage : public PreferencesPage
{
    Q_OBJECT

public:
    explicit SettingsProfilesPage(AppSettings *settings, QWidget *parent = nullptr);

    void load(const AppSettingsValues &values) override;
    void store(AppSettingsValues &) const override {} // nothing waits for OK here

    void setBeforeSaving(std::function<void()> run) { m_beforeSaving = std::move(run); }
    void setAfterReplacing(std::function<void()> run) { m_afterReplacing = std::move(run); }
    // Asks for a name (tests answer here instead of a dialog).
    void setNameAsker(std::function<QString(const QString &title)> ask) { m_ask = std::move(ask); }

private:
    void refresh();
    void replaced();
    QString askName(const QString &title);
    void report(const QString &error);

    AppSettings *m_settings;
    QListWidget *m_profiles;
    QListWidget *m_points;
    QLabel *m_temporary;
    QPushButton *m_keep;
    QPushButton *m_revert;
    std::function<void()> m_beforeSaving;
    std::function<void()> m_afterReplacing;
    std::function<QString(const QString &title)> m_ask;
};

} // namespace wplus

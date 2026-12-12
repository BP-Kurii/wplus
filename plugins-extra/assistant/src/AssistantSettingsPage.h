#pragma once

#include "AssistantSettings.h"

#include <wplus/PluginApi.h>

#include <QHash>
#include <QObject>
#include <QSet>

#include <functional>

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QPlainTextEdit;
class QPushButton;
class QSpinBox;
class QWidget;

namespace assistant {

class ChatSession;

// Preferences > Plugins > Assistant: the providers (address, API key, models), the user's own
// instructions, the context files, the token limit.
class AssistantSettingsPage : public QObject, public wplus::PluginSettingsPage
{
    Q_OBJECT

public:
    // `applied` runs after the settings and keys were saved.
    AssistantSettingsPage(wplus::PluginHost &host, std::function<void()> applied, QWidget *parent);
    QWidget *widget() override { return m_widget; }
    void apply() override;

private:
    void showProvider(int row);
    void keepProvider(); // the form into m_settings
    void fetchModels();
    void addProvider();
    void removeProvider();
    QString keyFor(const Provider &provider);

    wplus::PluginHost &m_host;
    std::function<void()> m_applied;
    AssistantSettings m_settings;
    QHash<QString, QString> m_newKeys; // typed, saved on apply
    QSet<QString> m_removedKeys;
    int m_row = -1;
    ChatSession *m_session = nullptr;

    QWidget *m_widget = nullptr;
    QListWidget *m_list = nullptr;
    QPushButton *m_remove = nullptr;
    QLineEdit *m_name = nullptr;
    QLabel *m_kind = nullptr;
    QLineEdit *m_url = nullptr;
    QLineEdit *m_key = nullptr;
    QPushButton *m_deleteKey = nullptr;
    QPlainTextEdit *m_models = nullptr;
    QPushButton *m_fetch = nullptr;
    QLabel *m_fetchState = nullptr;
    QPlainTextEdit *m_system = nullptr;
    QCheckBox *m_contextFiles = nullptr;
    QLineEdit *m_contextNames = nullptr;
    QSpinBox *m_maxTokens = nullptr;
    QCheckBox *m_autoCompare = nullptr;
    QCheckBox *m_maskSecrets = nullptr;
    QCheckBox *m_gitProtect = nullptr;
    QComboBox *m_cliTools = nullptr;
    QPlainTextEdit *m_secretPatterns = nullptr;
};

} // namespace assistant

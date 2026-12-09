// An external plugin for the tests: built as a separate .dll/.so that only
// uses the public plugin API, and loaded with QPluginLoader.

#include "SampleHelper.h"

#include <wplus/PluginApi.h>

#include <QAction>
#include <QLabel>
#include <QCoreApplication>
#include <QObject>
#include <QRegularExpression>

#include <algorithm>

namespace {

class SecretFilter : public wplus::DisplayFilter
{
public:
    std::vector<wplus::FilterRange> filter(QStringView line) const override
    {
        std::vector<wplus::FilterRange> ranges;
        for (qsizetype i = line.indexOf(u"secret"); i >= 0; i = line.indexOf(u"secret", i + 6))
            ranges.push_back({i, 6, wplus::FilterStyle::Blackout});
        return ranges;
    }
};

// Context menu entries (1.22): "Sample > Reverse" while something is selected.
class SampleMenu : public wplus::ContextMenuProvider
{
public:
    wplus::PluginHost *host = nullptr;
    void entries(const wplus::ContextMenuRequest &request, std::vector<wplus::ContextMenuEntry> &entries) override
    {
        if (request.selectionEnd > request.selectionStart)
            entries.push_back({QStringLiteral("reverse"), QStringLiteral("&Reverse"), {QStringLiteral("Sample")}});
    }
    void run(const wplus::ContextMenuRequest &, const QString &id) override
    {
        wplus::EditorAccess *editor = host ? host->activeEditor() : nullptr;
        if (id == QLatin1String("reverse") && editor) {
            QByteArray bytes = editor->selectedBytes();
            std::reverse(bytes.begin(), bytes.end());
            editor->replaceSelection(bytes);
        }
    }
};

// 1.47: a voice command for the speech plugin.
class SampleVoiceCommands : public wplus::VoiceCommandProvider
{
public:
    wplus::PluginHost *host = nullptr;
    std::vector<wplus::VoiceCommandInfo> voiceCommands(const QString &language) const override
    {
        if (language == QLatin1String("de"))
            return {{QStringLiteral("shout"), {QStringLiteral("Rufe {text}")}, QStringLiteral("Ruft den Text")}};
        return {{QStringLiteral("shout"), {QStringLiteral("Shout {text}")}, QStringLiteral("Shouts the text")}};
    }
    bool runVoiceCommand(const QString &id, const QMap<QString, QString> &values) override
    {
        host->setValue(QStringLiteral("voice"), id + QLatin1Char(':') + values.value(QStringLiteral("text")).toUpper());
        return true;
    }
};

class SamplePlugin : public QObject, public wplus::Plugin
{
    Q_OBJECT
    Q_PLUGIN_METADATA(IID WPLUS_PLUGIN_IID FILE "sample.json")
    Q_INTERFACES(wplus::Plugin)

public:
    QString id() const override { return QStringLiteral("org.wplus.test.sample"); }
    // Translated by the plugin's own catalog: translations/org.wplus.test.sample_de.ts.
    QString name() const override { return QCoreApplication::translate("SamplePlugin", "Sample"); }
    QString description() const override { return QStringLiteral("A plugin used by the tests."); }

    void initialize(wplus::PluginHost &host) override
    {
        m_host = &host;
        QAction *action = host.addMenuAction({QStringLiteral("Sample")}, QCoreApplication::translate("SamplePlugin", "Upper Case"),
                                             QStringLiteral("upperCase"));
        host.setValue(QStringLiteral("uiLanguage"), host.uiLanguage()); // 1.26
        action->setShortcut(QKeySequence(QStringLiteral("Ctrl+Alt+Shift+U")));
        // A shortcut without a menu entry (1.21).
        connect(host.addShortcut(QStringLiteral("lowerCase"), QStringLiteral("Lower Case"),
                                 QKeySequence(QStringLiteral("Ctrl+Alt+Shift+L"))),
                &QAction::triggered, this, [this] {
                    if (wplus::EditorAccess *editor = m_host->activeEditor())
                        editor->replaceSelection(editor->selectedBytes().toLower());
                });
        connect(action, &QAction::triggered, this, [this] {
            if (wplus::EditorAccess *editor = m_host->activeEditor())
                editor->replaceSelection(editor->selectedBytes().toUpper());
        });
        host.addDisplayFilter(&m_filter);
        m_menu.host = &host;
        host.addContextMenuProvider(&m_menu);
        host.setValue(QStringLiteral("initialized"), true);
        // 1.47: the other plugins' extensions, never its own.
        m_voice.host = &host;
        host.setValue(QStringLiteral("engines"), int(host.pluginExtensions(wplus::kLanguageEngineExtension).size()));
        host.setValue(QStringLiteral("ownVoice"), int(host.pluginExtensions(wplus::kVoiceCommandsExtension).size()));
        // Calls into the helper library next to the plugin (like zlib for a gzip plugin).
        host.setValue(QStringLiteral("answer"), wplus_sample_helper_answer());
        // 1.40: a toolbar button, the window's commands, find, count, the offline mode.
        QAction *button = host.addToolBarAction(QStringLiteral("Sample Button"), QIcon(), QStringLiteral("button"));
        button->setCheckable(true);
        host.setValue(QStringLiteral("commands"), int(host.commands().size()));
        host.setValue(QStringLiteral("offline"), host.isOffline());
        // 1.41: a widget in the status bar.
        auto *meter = new QLabel(QStringLiteral("sample meter"));
        meter->setObjectName(QStringLiteral("sampleMeter"));
        host.addStatusBarWidget(meter);
        connect(button, &QAction::toggled, this, [this](bool on) {
            if (on) {
                m_host->runCommand(QStringLiteral("sample.ran"));
                m_host->findText(QStringLiteral("needle"), false, true);
                m_host->countText(QStringLiteral("needle"), false, true);
                m_host->showStatusMessage(QStringLiteral("sample says hello"), 1000);
                // 1.42: a secret of its own (only here: in a window the store may be the real keychain).
                m_host->setSecret(QStringLiteral("token"), QStringLiteral("s3cret"));
                m_host->setValue(QStringLiteral("secret"), m_host->secret(QStringLiteral("token")).value_or(QStringLiteral("none")));
                if (wplus::EditorAccess *editor = m_host->activeEditor())
                    m_host->setValue(QStringLiteral("format"), editor->formatId());
            }
        });
    }
    void *extension(QByteArrayView name) override
    {
        return name == wplus::kVoiceCommandsExtension ? static_cast<wplus::VoiceCommandProvider *>(&m_voice) : nullptr;
    }
    void shutdown() override { m_host->removeDisplayFilter(&m_filter); }

private:
    wplus::PluginHost *m_host = nullptr;
    SecretFilter m_filter;
    SampleMenu m_menu;
    SampleVoiceCommands m_voice;
};

} // namespace

#include "SamplePlugin.moc"

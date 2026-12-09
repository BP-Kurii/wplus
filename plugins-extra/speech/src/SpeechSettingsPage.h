#pragma once

#include <wplus/PluginApi.h>

#include <QObject>
#include <QString>

#include <functional>

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QWidget;

namespace speech {

// What the plugin keeps in w+'s settings (PluginHost::value).
struct SpeechSettings
{
    QString engine = QStringLiteral("whisper");
    QString model = QStringLiteral("whisper-small"); // a Models id, or "custom"
    QString customModel;                             // a model file of the user's own
    QString language;                                // "de", "en", "auto"; empty: the UI language
    bool useGpu = true;
    QString microphone; // a device name; empty: the system's default
    bool shortContext = true; // Whisper's encoder only over the utterance (much faster)
    bool keepRecordings = false; // the last utterances as WAV files in <data>/speech/recordings

    static SpeechSettings load(const wplus::PluginHost &host);
    void save(wplus::PluginHost &host) const;
    // The model file to use; empty when it is not there.
    QString modelFile(const QString &dataDirectory) const;
    QString languageFor(const QString &uiLanguage) const { return language.isEmpty() ? uiLanguage : language; }
};

// Preferences > Plugins > Speech.
class SpeechSettingsPage : public QObject, public wplus::PluginSettingsPage
{
    Q_OBJECT

public:
    // `download` downloads a model (by id) and calls back when it is there (true) or failed.
    using Downloader = std::function<void(const QString &modelId, std::function<void(bool)> done)>;
    SpeechSettingsPage(wplus::PluginHost &host, const QString &backendFolder, Downloader download, QWidget *parent);
    QWidget *widget() override { return m_widget; }
    void apply() override;

private:
    void fillModels();
    void updateState();

    wplus::PluginHost &m_host;
    Downloader m_download;
    QWidget *m_widget = nullptr;
    QComboBox *m_engine = nullptr;
    QComboBox *m_model = nullptr;
    QPushButton *m_downloadButton = nullptr;
    QLabel *m_modelNote = nullptr;
    QLineEdit *m_customModel = nullptr;
    QComboBox *m_language = nullptr;
    QComboBox *m_microphone = nullptr;
    QCheckBox *m_gpu = nullptr;
    QCheckBox *m_keepRecordings = nullptr;
    QCheckBox *m_shortContext = nullptr;
    QLabel *m_devices = nullptr;
    bool m_hasGpu = false;
};

} // namespace speech

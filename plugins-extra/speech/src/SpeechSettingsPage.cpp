#include "SpeechSettingsPage.h"

#include "AudioCapture.h"
#include "CustomCommands.h"
#include "Models.h"
#include "WhisperRecognizer.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDesktopServices>
#include <QGroupBox>
#include <QUrl>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QPointer>
#include <QPushButton>
#include <QVBoxLayout>

namespace speech {

SpeechSettings SpeechSettings::load(const wplus::PluginHost &host)
{
    SpeechSettings s;
    s.engine = host.value(QStringLiteral("engine"), s.engine).toString();
    s.model = host.value(QStringLiteral("model"), s.model).toString();
    s.customModel = host.value(QStringLiteral("customModel")).toString();
    s.language = host.value(QStringLiteral("language")).toString();
    s.useGpu = host.value(QStringLiteral("useGpu"), s.useGpu).toBool();
    s.microphone = host.value(QStringLiteral("microphone")).toString();
    s.keepRecordings = host.value(QStringLiteral("keepRecordings"), false).toBool();
    s.shortContext = host.value(QStringLiteral("shortContext"), s.shortContext).toBool();
    return s;
}

void SpeechSettings::save(wplus::PluginHost &host) const
{
    host.setValue(QStringLiteral("engine"), engine);
    host.setValue(QStringLiteral("model"), model);
    host.setValue(QStringLiteral("customModel"), customModel);
    host.setValue(QStringLiteral("language"), language);
    host.setValue(QStringLiteral("useGpu"), useGpu);
    host.setValue(QStringLiteral("microphone"), microphone);
    host.setValue(QStringLiteral("keepRecordings"), keepRecordings);
    host.setValue(QStringLiteral("shortContext"), shortContext);
}

QString SpeechSettings::modelFile(const QString &dataDirectory) const
{
    if (model == QLatin1String("custom"))
        return QFileInfo::exists(customModel) ? customModel : QString();
    const ModelInfo *info = Models::find(model);
    return info && Models::isInstalled(dataDirectory, *info) ? Models::path(dataDirectory, *info) : QString();
}

SpeechSettingsPage::SpeechSettingsPage(wplus::PluginHost &host, const QString &backendFolder, Downloader download, QWidget *parent)
    : QObject(parent)
    , m_host(host)
    , m_download(std::move(download))
{
    const SpeechSettings settings = SpeechSettings::load(host);
    m_widget = new QWidget(parent);
    auto *layout = new QVBoxLayout(m_widget);
    auto *intro = new QLabel(tr("Speech is recognized on this computer; nothing is sent anywhere. The microphone button "
                                "starts voice commands, the dictation button writes what you say at the cursor until you say "
                                "\"End transcript\" or press the button again."),
                             m_widget);
    intro->setWordWrap(true);
    layout->addWidget(intro);
    auto *form = new QFormLayout;
    layout->addLayout(form);

    m_engine = new QComboBox(m_widget);
    m_engine->addItem(QStringLiteral("Whisper (whisper.cpp)"), QStringLiteral("whisper"));
    m_engine->addItem(tr("Vosk (follows in a later version)"), QStringLiteral("vosk"));
    m_engine->setItemData(1, 0, Qt::UserRole - 1); // not selectable yet
    m_engine->setCurrentIndex(qMax(0, m_engine->findData(settings.engine)));
    form->addRow(tr("Engine:"), m_engine);

    m_microphone = new QComboBox(m_widget);
    m_microphone->addItem(tr("Default of the system"), QString());
    for (const QString &name : AudioCapture::microphones())
        m_microphone->addItem(name, name);
    if (!settings.microphone.isEmpty() && m_microphone->findData(settings.microphone) < 0)
        m_microphone->addItem(tr("%1 (not connected)").arg(settings.microphone), settings.microphone);
    m_microphone->setCurrentIndex(qMax(0, m_microphone->findData(settings.microphone)));
    form->addRow(tr("Microphone:"), m_microphone);

    m_model = new QComboBox(m_widget);
    m_downloadButton = new QPushButton(tr("Download"), m_widget);
    auto *modelRow = new QHBoxLayout;
    modelRow->addWidget(m_model, 1);
    modelRow->addWidget(m_downloadButton);
    form->addRow(tr("Model:"), modelRow);
    m_modelNote = new QLabel(m_widget);
    m_modelNote->setWordWrap(true);
    form->addRow(QString(), m_modelNote);
    m_customModel = new QLineEdit(settings.customModel, m_widget);
    auto *browse = new QPushButton(tr("Browse..."), m_widget);
    auto *customRow = new QHBoxLayout;
    customRow->addWidget(m_customModel, 1);
    customRow->addWidget(browse);
    form->addRow(tr("Own model file:"), customRow);
    fillModels();
    m_model->setCurrentIndex(qMax(0, m_model->findData(settings.model)));

    m_language = new QComboBox(m_widget);
    m_language->addItem(tr("Like w+ (%1)").arg(QLocale(host.uiLanguage()).nativeLanguageName()), QString());
    m_language->addItem(QStringLiteral("Deutsch"), QStringLiteral("de"));
    m_language->addItem(QStringLiteral("English"), QStringLiteral("en"));
    m_language->addItem(tr("Detect automatically"), QStringLiteral("auto"));
    m_language->setCurrentIndex(qMax(0, m_language->findData(settings.language)));
    form->addRow(tr("Language:"), m_language);

    m_shortContext = new QCheckBox(tr("Fast recognition of short sentences (several times faster, a little less exact)"), m_widget);
    m_shortContext->setChecked(settings.shortContext);
    form->addRow(QString(), m_shortContext);
    m_gpu = new QCheckBox(tr("Use the graphics card when possible"), m_widget);
    m_gpu->setChecked(settings.useGpu);
    form->addRow(QString(), m_gpu);
    m_devices = new QLabel(m_widget);
    m_devices->setWordWrap(true);
    const QStringList devices = WhisperRecognizer::devices(backendFolder);
    for (const QString &device : devices)
        if (!device.startsWith(QLatin1String("CPU")))
            m_hasGpu = true;
    m_devices->setText(tr("Found: %1").arg(devices.isEmpty() ? tr("none") : devices.join(QStringLiteral(", "))));
    form->addRow(QString(), m_devices);
    m_keepRecordings = new QCheckBox(tr("Keep the last 10 recordings as WAV files (to find out why something was not recognized)"), m_widget);
    m_keepRecordings->setToolTip(QDir::toNativeSeparators(host.dataDirectory() + QStringLiteral("/speech/recordings")));
    m_keepRecordings->setChecked(settings.keepRecordings);
    form->addRow(QString(), m_keepRecordings);

    // The user's own commands (JSON) and those of other plugins.
    auto *own = new QGroupBox(tr("Your commands"), m_widget);
    auto *ownLayout = new QVBoxLayout(own);
    const QString folder = CustomCommands::folder(host.dataDirectory());
    auto *ownIntro = new QLabel(tr("Your own phrases, one JSON file each or several in %1 (see the plugin's README): run a "
                                   "command (\"command\"), several spoken commands in a row (\"do\") or insert text "
                                   "(\"insert\"); {name} in a phrase takes the words said. They are read when the "
                                   "microphone is switched on.")
                                    .arg(QDir::toNativeSeparators(folder)),
                                own);
    ownIntro->setWordWrap(true);
    ownIntro->setTextInteractionFlags(Qt::TextSelectableByMouse);
    ownLayout->addWidget(ownIntro);
    QStringList problems;
    const std::vector<CustomCommand> commands = CustomCommands::load(folder, &problems);
    QStringList found;
    for (const CustomCommand &command : commands)
        found << command.phrases.first();
    auto *ownState = new QLabel(own);
    ownState->setObjectName(QStringLiteral("ownCommandsState"));
    ownState->setWordWrap(true);
    ownState->setTextInteractionFlags(Qt::TextSelectableByMouse);
    QString state = found.isEmpty() ? tr("None yet.") : tr("Found: %1").arg(found.join(QStringLiteral(", ")));
    if (!problems.isEmpty())
        state += QStringLiteral("\n") + tr("Mistakes: %1").arg(problems.join(QStringLiteral("; ")));
    QStringList others;
    for (void *extension : host.pluginExtensions(wplus::kVoiceCommandsExtension))
        for (const wplus::VoiceCommandInfo &info : static_cast<wplus::VoiceCommandProvider *>(extension)->voiceCommands(host.uiLanguage()))
            if (!info.phrases.isEmpty())
                others << info.phrases.first();
    if (!others.isEmpty())
        state += QStringLiteral("\n") + tr("From other plugins: %1").arg(others.join(QStringLiteral(", ")));
    ownState->setText(state);
    ownLayout->addWidget(ownState);
    auto *openFolder = new QPushButton(tr("Open Folder"), own);
    connect(openFolder, &QPushButton::clicked, this, [folder] {
        QDir().mkpath(folder);
        QDesktopServices::openUrl(QUrl::fromLocalFile(folder));
    });
    auto *openRow = new QHBoxLayout;
    openRow->addWidget(openFolder);
    openRow->addStretch();
    ownLayout->addLayout(openRow);
    layout->addWidget(own);
    layout->addStretch();

    connect(m_model, &QComboBox::currentIndexChanged, this, &SpeechSettingsPage::updateState);
    connect(browse, &QPushButton::clicked, this, [this] {
        const QString file = QFileDialog::getOpenFileName(m_widget, tr("Speech Model"), m_customModel->text(),
                                                          tr("Whisper models (*.bin);;All files (*)"));
        if (!file.isEmpty()) {
            m_customModel->setText(file);
            m_model->setCurrentIndex(m_model->findData(QStringLiteral("custom")));
        }
    });
    connect(m_downloadButton, &QPushButton::clicked, this, [this] {
        const QString id = m_model->currentData().toString();
        m_downloadButton->setEnabled(false);
        m_download(id, [self = QPointer<SpeechSettingsPage>(this), id](bool) {
            if (!self)
                return; // the preferences were closed meanwhile
            self->fillModels();
            self->m_model->setCurrentIndex(qMax(0, self->m_model->findData(id)));
            self->updateState();
        });
    });
    updateState();
}

void SpeechSettingsPage::fillModels()
{
    const QString current = m_model->currentData().toString();
    const QSignalBlocker blocker(m_model);
    m_model->clear();
    const QString data = m_host.dataDirectory();
    for (const ModelInfo &model : Models::all()) {
        const QString size = QLocale().formattedDataSize(model.size, 0);
        const QString state = Models::isInstalled(data, model) ? tr("installed") : size;
        m_model->addItem(QStringLiteral("%1  (%2)").arg(model.name, state), model.id);
    }
    m_model->addItem(tr("Own model file"), QStringLiteral("custom"));
    if (!current.isEmpty())
        m_model->setCurrentIndex(qMax(0, m_model->findData(current)));
}

void SpeechSettingsPage::updateState()
{
    const QString id = m_model->currentData().toString();
    const ModelInfo *model = Models::find(id);
    const bool installed = model && Models::isInstalled(m_host.dataDirectory(), *model);
    m_downloadButton->setVisible(model != nullptr);
    m_downloadButton->setEnabled(model && !installed);
    QString note = model ? model->note : tr("A Whisper model in the ggml format (.bin).");
    if (model && model->size > 400'000'000 && !m_hasGpu)
        note += QLatin1Char(' ') + tr("No graphics card was found: on the processor this model needs several seconds per sentence "
                                      "and long to load; \"Small\" or \"Base\" are faster.");
    m_modelNote->setText(note);
    m_customModel->setEnabled(id == QLatin1String("custom"));
}

void SpeechSettingsPage::apply()
{
    SpeechSettings s = SpeechSettings::load(m_host);
    s.engine = m_engine->currentData().toString();
    s.model = m_model->currentData().toString();
    s.customModel = m_customModel->text().trimmed();
    s.language = m_language->currentData().toString();
    s.useGpu = m_gpu->isChecked();
    s.microphone = m_microphone->currentData().toString();
    s.keepRecordings = m_keepRecordings->isChecked();
    s.shortContext = m_shortContext->isChecked();
    s.save(m_host);
}

} // namespace speech

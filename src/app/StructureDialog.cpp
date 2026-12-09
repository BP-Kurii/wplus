#include "StructureDialog.h"

#include "core/BinaryTemplate.h"
#include "core/ByteInspector.h"

#include <QCheckBox>
#include <QDateTime>
#include <QHash>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFontDatabase>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSaveFile>
#include <QStringDecoder>
#include <QVBoxLayout>

namespace wplus {

namespace {

constexpr int kWholeTemplate = -1;

bool isTemplateFile(const QString &path)
{
    return path.endsWith(QLatin1String(".bt"), Qt::CaseInsensitive);
}

QString offsetText(qint64 offset)
{
    return QStringLiteral("0x") + QString::number(offset, 16).toUpper();
}

} // namespace

QString StructureDialog::folder(const QString &dataDirectory)
{
    return dataDirectory + QStringLiteral("/structs");
}

std::optional<QString> StructureDialog::readText(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return std::nullopt;
    const QByteArray bytes = file.read(16 * 1024 * 1024);
    QStringDecoder utf8(QStringDecoder::Utf8);
    const QString text = utf8.decode(bytes);
    if (!utf8.hasError())
        return text;
    return QString::fromLatin1(bytes); // 010's templates are often ANSI
}

std::optional<AppliedStructure> StructureDialog::automaticFor(const QString &folder, const QString &filePath, QByteArrayView head)
{
    struct Header
    {
        QDateTime modified;
        qint64 size = -1;
        QString mask;
        QString id;
    };
    static QHash<QString, Header> cache; // GUI thread only
    const QFileInfoList files =
        QDir(folder).entryInfoList({QStringLiteral("*.bt")}, QDir::Files | QDir::Readable, QDir::Name | QDir::IgnoreCase);
    int best = 0;
    QString chosen;
    for (const QFileInfo &info : files) {
        const QString path = info.absoluteFilePath();
        Header &header = cache[path];
        if (header.modified != info.lastModified() || header.size != info.size()) {
            header.modified = info.lastModified();
            header.size = info.size();
            QFile file(path);
            const QByteArray bytes = file.open(QIODevice::ReadOnly) ? file.read(8192) : QByteArray();
            std::tie(header.mask, header.id) = BinaryTemplate::readHeader(QString::fromLatin1(bytes));
        }
        const bool mask = !header.mask.isEmpty() && BinaryTemplate::matchesFileMask(header.mask, filePath);
        const bool id = !header.id.isEmpty() && BinaryTemplate::matchesIdBytes(header.id, head);
        // A template whose ID bytes are given but do not match is not for this file.
        const int score = mask && id ? 3 : mask && header.id.isEmpty() ? 2 : id ? 1 : 0;
        if (score > best) {
            best = score;
            chosen = path;
        }
    }
    if (chosen.isEmpty())
        return std::nullopt;
    AppliedStructure structure;
    structure.file = chosen; // the whole template from the start, packed (010)
    return structure;
}

std::optional<BinaryAnalysis::Overlay> StructureDialog::overlayFor(const AppliedStructure &structure, const QString &folder,
                                                                   QString *error)
{
    QString source = structure.text;
    if (!structure.file.isEmpty()) {
        const std::optional<QString> text = readText(structure.file);
        if (!text) {
            if (error)
                *error = tr("%1 cannot be read.").arg(QDir::toNativeSeparators(structure.file));
            return std::nullopt;
        }
        source = *text;
    }
    const QString base = structure.file.isEmpty() ? QString() : QFileInfo(structure.file).absolutePath();
    const auto include = [base, folder](const QString &name, const QString &) -> std::optional<QString> {
        for (const QString &dir : {base, folder}) {
            if (dir.isEmpty())
                continue;
            const QString path = QDir(dir).filePath(name);
            if (QFileInfo(path).isFile())
                return readText(path);
        }
        return std::nullopt;
    };
    BinaryTemplate::ParseError parseError;
    const QString name = structure.file.isEmpty() ? tr("structure") : structure.file;
    auto program = BinaryTemplate::parse(source, name, include, &parseError);
    if (!program) {
        if (error)
            *error = tr("%1, line %2: %3").arg(QFileInfo(parseError.file).fileName()).arg(parseError.line).arg(parseError.message);
        return std::nullopt;
    }
    BinaryAnalysis::Overlay overlay;
    overlay.program = program;
    overlay.options.start = structure.offset;
    overlay.options.type = structure.type;
    overlay.options.bigEndian = structure.bigEndian;
    overlay.options.alignFields = structure.aligned;
    const QString what = !structure.type.isEmpty() ? structure.type
        : !structure.file.isEmpty()                ? QFileInfo(structure.file).fileName()
                                                   : tr("Template");
    overlay.label = tr("%1 @ %2").arg(what, offsetText(structure.offset));
    return overlay;
}

StructureDialog::StructureDialog(const QString &folder, const AppliedStructure &preset, QWidget *parent)
    : QDialog(parent)
    , m_folder(folder)
    , m_presetType(preset.type)
    , m_caretOffset(preset.offset)
{
    setWindowTitle(tr("Apply Structure"));
    auto *layout = new QVBoxLayout(this);

    auto *fileRow = new QHBoxLayout;
    fileRow->addWidget(new QLabel(tr("&Definition:")));
    m_files = new QComboBox;
    m_files->setSizeAdjustPolicy(QComboBox::AdjustToContents);
    qobject_cast<QLabel *>(fileRow->itemAt(0)->widget())->setBuddy(m_files);
    fileRow->addWidget(m_files, 1);
    auto *open = new QPushButton(tr("&Open..."));
    auto *save = new QPushButton(tr("&Save As..."));
    fileRow->addWidget(open);
    fileRow->addWidget(save);
    layout->addLayout(fileRow);

    m_text = new QPlainTextEdit;
    m_text->setObjectName(QStringLiteral("structureText"));
    m_text->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    m_text->setLineWrapMode(QPlainTextEdit::NoWrap);
    m_text->setPlaceholderText(tr("Paste C structures or an 010 Editor template (.bt) here, or open a file.\n\n"
                                  "struct HEADER {\n    char magic[4];\n    uint32_t size;\n    uint16_t count;\n};"));
    m_text->setMinimumSize(560, 300);
    layout->addWidget(m_text, 1);
    m_status = new QLabel;
    m_status->setObjectName(QStringLiteral("structureStatus"));
    m_status->setWordWrap(true);
    m_status->setTextInteractionFlags(Qt::TextSelectableByMouse);
    layout->addWidget(m_status);

    auto *form = new QFormLayout;
    m_type = new QComboBox;
    m_type->setObjectName(QStringLiteral("structureType"));
    form->addRow(tr("&Apply:"), m_type);
    m_offset = new QLineEdit(offsetText(preset.offset));
    m_offset->setObjectName(QStringLiteral("structureOffset"));
    m_offset->setToolTip(tr("Decimal, 0x hex, or +/- from the caret"));
    form->addRow(tr("At &offset:"), m_offset);
    m_order = new QComboBox;
    m_order->addItem(tr("Little endian (Intel)"));
    m_order->addItem(tr("Big endian (Motorola, network)"));
    m_order->setCurrentIndex(preset.bigEndian ? 1 : 0);
    form->addRow(tr("&Byte order:"), m_order);
    m_aligned = new QCheckBox(tr("Align fields as a C compiler does (#pragma pack is honored)"));
    m_aligned->setToolTip(tr("Off: every field follows the previous one without gaps, as in 010 Editor"));
    m_aligned->setChecked(preset.aligned);
    form->addRow(QString(), m_aligned);
    layout->addLayout(form);

    m_buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    m_buttons->button(QDialogButtonBox::Ok)->setText(tr("Apply"));
    layout->addWidget(m_buttons);
    connect(m_buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(m_buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(open, &QPushButton::clicked, this, &StructureDialog::openFile);
    connect(save, &QPushButton::clicked, this, &StructureDialog::saveAs);

    m_parseTimer.setSingleShot(true);
    m_parseTimer.setInterval(300);
    connect(&m_parseTimer, &QTimer::timeout, this, &StructureDialog::parseNow);
    connect(m_text, &QPlainTextEdit::textChanged, this, [this] { m_parseTimer.start(); });
    connect(m_type, &QComboBox::activated, this, &StructureDialog::typeChosen);

    if (!preset.file.isEmpty() && QFileInfo(preset.file).isFile()) {
        fillFiles(preset.file);
        loadFile(preset.file);
        m_offset->setText(offsetText(preset.offset));
        m_aligned->setChecked(preset.aligned);
    } else {
        fillFiles(QString());
        m_text->setPlainText(preset.text);
    }
    connect(m_files, &QComboBox::activated, this, [this] {
        const QString path = m_files->currentData().toString();
        if (!path.isEmpty())
            loadFile(path);
    });
    parseNow();
}

void StructureDialog::fillFiles(const QString &select)
{
    const QSignalBlocker blocker(m_files);
    m_files->clear();
    m_files->addItem(tr("(typed here)"), QString());
    const QDir dir(m_folder);
    const QStringList names = dir.entryList({QStringLiteral("*.bt"), QStringLiteral("*.h"), QStringLiteral("*.hpp"),
                                             QStringLiteral("*.c"), QStringLiteral("*.txt")},
                                            QDir::Files, QDir::Name | QDir::IgnoreCase);
    for (const QString &name : names)
        m_files->addItem(name, dir.filePath(name));
    if (!select.isEmpty()) {
        int index = m_files->findData(select);
        if (index < 0) {
            m_files->addItem(QDir::toNativeSeparators(select), select);
            index = m_files->count() - 1;
        }
        m_files->setCurrentIndex(index);
    }
}

void StructureDialog::loadFile(const QString &path)
{
    const std::optional<QString> text = readText(path);
    if (!text) {
        QMessageBox::warning(this, windowTitle(), tr("%1 cannot be read.").arg(QDir::toNativeSeparators(path)));
        return;
    }
    m_file = path;
    m_fileText = *text;
    const QSignalBlocker blocker(m_text);
    m_text->setPlainText(*text);
    // 010 templates run from the start of the file; C headers describe one type at the caret.
    const bool isTemplate = isTemplateFile(path);
    m_aligned->setChecked(!isTemplate);
    m_presetType = isTemplate ? QString() : m_presetType;
    m_offset->setText(offsetText(isTemplate ? 0 : m_caretOffset));
    parseNow();
}

void StructureDialog::openFile()
{
    const QString path = QFileDialog::getOpenFileName(this, tr("Open Structure"), m_file.isEmpty() ? m_folder : QFileInfo(m_file).absolutePath(),
                                                      tr("Templates and C headers (*.bt *.h *.hpp *.c *.txt);;All files (*)"));
    if (path.isEmpty())
        return;
    fillFiles(path);
    loadFile(path);
}

void StructureDialog::saveAs()
{
    QDir().mkpath(m_folder);
    const QString suggested = m_file.isEmpty() ? QDir(m_folder).filePath(QStringLiteral("structure.h")) : QDir(m_folder).filePath(QFileInfo(m_file).fileName());
    const QString path = QFileDialog::getSaveFileName(this, tr("Save Structure"), suggested,
                                                      tr("Templates and C headers (*.bt *.h *.hpp *.c *.txt);;All files (*)"));
    if (path.isEmpty())
        return;
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(m_text->toPlainText().toUtf8()) < 0 || !file.commit()) {
        QMessageBox::warning(this, windowTitle(), tr("%1 cannot be written.").arg(QDir::toNativeSeparators(path)));
        return;
    }
    m_file = path;
    m_fileText = m_text->toPlainText();
    fillFiles(path);
}

void StructureDialog::parseNow()
{
    m_parseTimer.stop();
    AppliedStructure probe = structure();
    probe.file.clear(); // the text as it is now
    probe.text = m_text->toPlainText();
    // includes next to the file the text came from
    const QString folder = m_folder;
    QString error;
    std::optional<BinaryAnalysis::Overlay> overlay;
    if (!probe.text.trimmed().isEmpty()) {
        if (!m_file.isEmpty() && probe.text == m_fileText) {
            AppliedStructure fromFile = probe;
            fromFile.file = m_file;
            overlay = overlayFor(fromFile, folder, &error);
        } else {
            overlay = overlayFor(probe, folder, &error);
        }
    }
    const QString previous = m_type->currentIndex() >= 0 ? m_type->currentText() : QString();
    const int previousData = m_type->currentIndex() >= 0 ? m_type->currentData().toInt() : 0;
    m_type->clear();
    if (!overlay) {
        m_status->setText(error.isEmpty() ? QString() : QStringLiteral("<span style=\"color:#c0392b\">%1</span>").arg(error.toHtmlEscaped()));
        m_buttons->button(QDialogButtonBox::Ok)->setEnabled(false);
        return;
    }
    const QStringList types = overlay->program->typeNames();
    m_type->addItem(tr("The whole template, run from the offset"), kWholeTemplate);
    for (int k = 0; k < types.size(); ++k)
        m_type->addItem(types.at(k), k);
    int index = -1;
    if (!m_presetType.isEmpty())
        index = m_type->findText(m_presetType);
    if (index < 0 && !previous.isEmpty() && previousData != kWholeTemplate)
        index = m_type->findText(previous);
    if (index < 0) // templates run as a whole, headers apply their first type
        index = isTemplateFile(m_file) || types.isEmpty() || (previousData == kWholeTemplate && !previous.isEmpty()) ? 0 : 1;
    m_type->setCurrentIndex(index);
    m_status->setText(types.isEmpty() ? tr("No types; the template is run as a whole.")
                                      : tr("%n type(s): %1", nullptr, int(types.size())).arg(types.mid(0, 8).join(QStringLiteral(", "))
                                                                                            + (types.size() > 8 ? QStringLiteral(", …") : QString())));
    m_buttons->button(QDialogButtonBox::Ok)->setEnabled(true);
}

void StructureDialog::typeChosen()
{
    m_presetType = m_type->currentData().toInt() == kWholeTemplate ? QString() : m_type->currentText();
}

AppliedStructure StructureDialog::structure() const
{
    AppliedStructure structure;
    const QString text = m_text->toPlainText();
    if (!m_file.isEmpty() && text == m_fileText)
        structure.file = m_file;
    else
        structure.text = text;
    structure.type = m_type->currentIndex() >= 0 && m_type->currentData().toInt() != kWholeTemplate ? m_type->currentText() : QString();
    structure.offset = parseOffset(m_offset->text(), m_caretOffset).value_or(m_caretOffset);
    structure.bigEndian = m_order->currentIndex() == 1;
    structure.aligned = m_aligned->isChecked();
    return structure;
}

} // namespace wplus

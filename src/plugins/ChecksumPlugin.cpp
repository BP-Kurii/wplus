#include "ChecksumPlugin.h"

#include "AnalysisHashes.h"

#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QCryptographicHash>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFontDatabase>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QPointer>
#include <QProgressBar>
#include <QPushButton>
#include <QRadioButton>
#include <QRegularExpression>
#include <QThreadPool>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <array>
#include <optional>

namespace wplus {

namespace {

// Readable on light and dark backgrounds.
bool darkTheme(const QWidget *widget)
{
    const QPalette &p = widget->palette();
    return p.color(QPalette::WindowText).lightnessF() > p.color(QPalette::Window).lightnessF();
}

constexpr qint64 kChunk = 4 * 1024 * 1024;

std::optional<QCryptographicHash::Algorithm> cryptoAlgorithm(const QString &id)
{
    static const std::vector<std::pair<QString, QCryptographicHash::Algorithm>> table{
        {QStringLiteral("md5"), QCryptographicHash::Md5},
        {QStringLiteral("sha1"), QCryptographicHash::Sha1},
        {QStringLiteral("sha224"), QCryptographicHash::Sha224},
        {QStringLiteral("sha256"), QCryptographicHash::Sha256},
        {QStringLiteral("sha384"), QCryptographicHash::Sha384},
        {QStringLiteral("sha512"), QCryptographicHash::Sha512},
        {QStringLiteral("sha3-256"), QCryptographicHash::Sha3_256},
        {QStringLiteral("sha3-512"), QCryptographicHash::Sha3_512},
        {QStringLiteral("blake2b-512"), QCryptographicHash::Blake2b_512},
    };
    for (const auto &[name, algorithm] : table) {
        if (name == id)
            return algorithm;
    }
    return std::nullopt;
}

// CRC-32 (IEEE 802.3, as in ZIP, PNG and zlib).
const std::array<quint32, 256> &crcTable()
{
    static const std::array<quint32, 256> table = [] {
        std::array<quint32, 256> t{};
        for (quint32 i = 0; i < 256; ++i) {
            quint32 c = i;
            for (int k = 0; k < 8; ++k)
                c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            t[i] = c;
        }
        return t;
    }();
    return table;
}

QString normalizedHex(const QString &text)
{
    QString value = text.trimmed();
    // "SHA256 (file) = abc..." (BSD style) and "sha256:abc..."
    if (const qsizetype equals = value.lastIndexOf(QLatin1Char('=')); equals >= 0)
        value = value.mid(equals + 1);
    if (const qsizetype colon = value.indexOf(QLatin1Char(':')); colon >= 0 && colon < 12
        && !value.left(colon).contains(QRegularExpression(QStringLiteral("^[0-9a-fA-F]+$"))))
        value = value.mid(colon + 1);
    // "abc...  file.iso" (sha256sum style): the first word.
    value = value.trimmed();
    static const QRegularExpression separators(QStringLiteral("[\\s:-]"));
    const QStringList words = value.split(QRegularExpression(QStringLiteral("\\s{2,}|\\s\\*")), Qt::SkipEmptyParts);
    if (words.size() > 1)
        value = words.first();
    value.remove(separators);
    return value.toLower();
}

} // namespace

// ---------------------------------------------------------------- Checksums

struct Checksums::State
{
    std::vector<std::pair<QString, std::unique_ptr<QCryptographicHash>>> hashes;
    bool crc = false;
    quint32 crcValue = 0xFFFFFFFFu;
    std::optional<Tlsh> tlsh;
    // ssdeep, imphash and the Rich header hash need the whole data again (compute() fills them).
    std::vector<std::pair<QString, QString>> later;
    QStringList order;
};

bool Checksums::needsWholeData(const QString &id)
{
    return id == QLatin1String("ssdeep") || id == QLatin1String("imphash") || id == QLatin1String("rich");
}

bool Checksums::isCaseSensitive(const QString &id)
{
    return id == QLatin1String("ssdeep");
}

const std::vector<Checksums::Algorithm> &Checksums::algorithms()
{
    static const std::vector<Algorithm> list{
        {QStringLiteral("crc32"), QStringLiteral("CRC32")},       {QStringLiteral("md5"), QStringLiteral("MD5")},
        {QStringLiteral("sha1"), QStringLiteral("SHA-1")},        {QStringLiteral("sha224"), QStringLiteral("SHA-224")},
        {QStringLiteral("sha256"), QStringLiteral("SHA-256")},    {QStringLiteral("sha384"), QStringLiteral("SHA-384")},
        {QStringLiteral("sha512"), QStringLiteral("SHA-512")},    {QStringLiteral("sha3-256"), QStringLiteral("SHA3-256")},
        {QStringLiteral("sha3-512"), QStringLiteral("SHA3-512")}, {QStringLiteral("blake2b-512"), QStringLiteral("BLAKE2b-512")},
        // for analysing programs and finding similar files
        {QStringLiteral("imphash"), QStringLiteral("Imphash")},   {QStringLiteral("rich"), QStringLiteral("Rich header hash")},
        {QStringLiteral("ssdeep"), QStringLiteral("ssdeep")},     {QStringLiteral("tlsh"), QStringLiteral("TLSH")},
    };
    return list;
}

QString Checksums::nameOf(const QString &id)
{
    for (const Algorithm &algorithm : algorithms()) {
        if (algorithm.id == id)
            return algorithm.name;
    }
    return id;
}

Checksums::Checksums(const QStringList &ids)
    : m_state(std::make_unique<State>())
{
    for (const Algorithm &algorithm : algorithms()) {
        if (!ids.contains(algorithm.id))
            continue;
        if (algorithm.id == QLatin1String("crc32")) {
            m_state->crc = true;
            m_state->order << algorithm.id;
        } else if (algorithm.id == QLatin1String("tlsh")) {
            m_state->tlsh.emplace();
            m_state->order << algorithm.id;
        } else if (needsWholeData(algorithm.id)) {
            m_state->later.emplace_back(algorithm.id, QString());
            m_state->order << algorithm.id;
        } else if (const auto crypto = cryptoAlgorithm(algorithm.id); crypto && QCryptographicHash::supportsAlgorithm(*crypto)) {
            m_state->hashes.emplace_back(algorithm.id, std::make_unique<QCryptographicHash>(*crypto));
            m_state->order << algorithm.id;
        }
    }
}

Checksums::~Checksums() = default;

void Checksums::add(QByteArrayView bytes)
{
    for (auto &[id, hash] : m_state->hashes)
        hash->addData(bytes);
    if (m_state->crc) {
        const auto &table = crcTable();
        quint32 c = m_state->crcValue;
        for (const char byte : bytes)
            c = table[(c ^ quint8(byte)) & 0xFF] ^ (c >> 8);
        m_state->crcValue = c;
    }
    if (m_state->tlsh)
        m_state->tlsh->add(bytes);
}

Checksums::Results Checksums::results() const
{
    Results results;
    for (const QString &id : m_state->order) {
        if (id == QLatin1String("crc32")) {
            results.emplace_back(id, QStringLiteral("%1").arg(m_state->crcValue ^ 0xFFFFFFFFu, 8, 16, QLatin1Char('0')));
            continue;
        }
        if (id == QLatin1String("tlsh")) {
            results.emplace_back(id, m_state->tlsh->digest());
            continue;
        }
        for (const auto &[laterId, value] : m_state->later) {
            if (laterId == id)
                results.emplace_back(id, value);
        }
        for (const auto &[hashId, hash] : m_state->hashes) {
            if (hashId == id)
                results.emplace_back(id, QString::fromLatin1(hash->result().toHex()));
        }
    }
    return results;
}

Checksums::Results Checksums::compute(const QStringList &ids, qint64 size,
                                      const std::function<QByteArray(qint64, qint64)> &read,
                                      const std::atomic_bool &cancelled, const std::function<void(qint64)> &progress)
{
    Checksums sums(ids);
    for (qint64 position = 0; position < size; position += kChunk) {
        if (cancelled)
            return {};
        const QByteArray chunk = read(position, std::min(kChunk, size - position));
        if (chunk.isEmpty())
            break; // the source got shorter (e.g. a file being written)
        sums.add(chunk);
        if (progress)
            progress(position + chunk.size());
    }
    for (auto &[id, value] : sums.m_state->later) {
        if (cancelled)
            return {};
        if (id == QLatin1String("ssdeep"))
            value = ssdeepHash(read, size, cancelled);
        else if (id == QLatin1String("imphash"))
            value = imphash(read, size);
        else if (id == QLatin1String("rich"))
            value = richHeaderHash(read, size);
    }
    if (cancelled)
        return {};
    return sums.results();
}

QString Checksums::match(const QString &expected, const Results &results)
{
    const QString wanted = normalizedHex(expected);
    const QString raw = expected.trimmed();
    for (const auto &[id, value] : results) {
        if (value.isEmpty())
            continue;
        if (!wanted.isEmpty() && value == wanted)
            return id;
        // ssdeep ("96:abc:def") and TLSH ("T1A2...") keep their colons and letters.
        if (id == QLatin1String("ssdeep") && raw == value)
            return id;
        if (id == QLatin1String("tlsh") && raw.compare(value, Qt::CaseInsensitive) == 0)
            return id;
    }
    return {};
}

// ---------------------------------------------------------------- dialog

ChecksumDialog::ChecksumDialog(PluginHost &host, QWidget *parent)
    : QDialog(parent)
    , m_host(host)
    , m_selection(new QRadioButton(tr("&Selection"), this))
    , m_text(new QRadioButton(tr("&Text of the document"), this))
    , m_file(new QRadioButton(tr("&File:"), this))
    , m_path(new QLineEdit(this))
    , m_browse(new QPushButton(tr("&Browse..."), this))
    , m_uppercase(new QCheckBox(tr("&Uppercase"), this))
    , m_calculate(new QPushButton(tr("&Calculate"), this))
    , m_cancel(new QPushButton(tr("Cancel"), this))
    , m_progress(new QProgressBar(this))
    , m_list(new QTreeWidget(this))
    , m_copyAll(new QPushButton(tr("Copy &All"), this))
    , m_expected(new QLineEdit(this))
    , m_verdict(new QLabel(this))
{
    setWindowTitle(tr("Checksums"));
    setAttribute(Qt::WA_DeleteOnClose);
    for (auto [widget, name] : {std::pair<QWidget *, const char *>{m_selection, "sourceSelection"}, {m_text, "sourceText"},
                                {m_file, "sourceFile"}, {m_path, "path"}, {m_uppercase, "uppercase"},
                                {m_calculate, "calculate"}, {m_cancel, "cancel"}, {m_list, "results"},
                                {m_copyAll, "copyAll"}, {m_expected, "expected"}, {m_verdict, "verdict"}})
        widget->setObjectName(QString::fromLatin1(name));

    // Source
    auto *source = new QGroupBox(tr("Source"), this);
    auto *sourceLayout = new QGridLayout(source);
    m_text->setToolTip(tr("The text in the editor, including unsaved changes. For the file as it is saved, choose File."));
    sourceLayout->addWidget(m_selection, 0, 0, 1, 3);
    sourceLayout->addWidget(m_text, 1, 0, 1, 3);
    sourceLayout->addWidget(m_file, 2, 0);
    sourceLayout->addWidget(m_path, 2, 1);
    sourceLayout->addWidget(m_browse, 2, 2);

    // Algorithms (the choice is remembered)
    auto *algorithms = new QGroupBox(tr("Algorithms"), this);
    auto *algorithmLayout = new QGridLayout(algorithms);
    const QStringList chosen = m_host.value(QStringLiteral("algorithms"),
                                            QStringList{QStringLiteral("crc32"), QStringLiteral("md5"), QStringLiteral("sha1"),
                                                        QStringLiteral("sha256"), QStringLiteral("sha512")})
                                   .toStringList();
    int index = 0;
    for (const Checksums::Algorithm &algorithm : Checksums::algorithms()) {
        auto *box = new QCheckBox(algorithm.name, algorithms);
        box->setObjectName(QStringLiteral("algorithm:") + algorithm.id);
        box->setChecked(chosen.contains(algorithm.id));
        algorithmLayout->addWidget(box, index % 5, index / 5);
        m_algorithms.emplace_back(algorithm.id, box);
        ++index;
    }
    m_uppercase->setChecked(m_host.value(QStringLiteral("uppercase"), false).toBool());
    algorithmLayout->addWidget(m_uppercase, 5, 0, 1, 2);

    // Results
    m_list->setHeaderLabels({tr("Algorithm"), tr("Checksum")});
    m_list->setRootIsDecorated(false);
    m_list->setSelectionMode(QAbstractItemView::ExtendedSelection);
    m_list->header()->setStretchLastSection(true);
    m_list->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    m_list->setToolTip(tr("Double-click copies a checksum"));
    m_expected->setPlaceholderText(tr("Paste an expected checksum, e.g. from a download page"));
    m_expected->setClearButtonEnabled(true);
    m_progress->setRange(0, 1000);
    m_progress->hide();
    m_cancel->hide();

    auto *buttons = new QHBoxLayout;
    buttons->addWidget(m_progress, 1);
    buttons->addStretch();
    buttons->addWidget(m_cancel);
    buttons->addWidget(m_calculate);
    auto *compareRow = new QHBoxLayout;
    compareRow->addWidget(new QLabel(tr("Compare &with:"), this));
    compareRow->addWidget(m_expected, 1);
    qobject_cast<QLabel *>(compareRow->itemAt(0)->widget())->setBuddy(m_expected);
    auto *resultRow = new QHBoxLayout;
    resultRow->addWidget(m_verdict, 1);
    resultRow->addWidget(m_copyAll);
    auto *close = new QPushButton(tr("Close"), this);
    resultRow->addWidget(close);

    auto *layout = new QVBoxLayout(this);
    auto *top = new QHBoxLayout;
    top->addWidget(source, 3);
    top->addWidget(algorithms, 2);
    layout->addLayout(top);
    layout->addLayout(buttons);
    layout->addWidget(m_list, 1);
    layout->addLayout(compareRow);
    layout->addLayout(resultRow);
    resize(720, 520);
    m_calculate->setDefault(true);

    connect(m_calculate, &QPushButton::clicked, this, &ChecksumDialog::calculate);
    connect(m_cancel, &QPushButton::clicked, this, &ChecksumDialog::cancel);
    connect(m_browse, &QPushButton::clicked, this, &ChecksumDialog::browse);
    connect(close, &QPushButton::clicked, this, &QDialog::reject);
    connect(m_expected, &QLineEdit::textChanged, this, &ChecksumDialog::compare);
    connect(m_uppercase, &QCheckBox::toggled, this, [this](bool on) {
        m_host.setValue(QStringLiteral("uppercase"), on);
        showResults();
    });
    connect(m_path, &QLineEdit::textEdited, this, [this] { m_file->setChecked(true); });
    connect(m_list, &QTreeWidget::itemDoubleClicked, this, [](QTreeWidgetItem *item) {
        QGuiApplication::clipboard()->setText(item->text(1));
    });
    connect(m_copyAll, &QPushButton::clicked, this, [this] {
        QStringList lines;
        for (int i = 0; i < m_list->topLevelItemCount(); ++i)
            lines << QStringLiteral("%1: %2").arg(m_list->topLevelItem(i)->text(0), m_list->topLevelItem(i)->text(1));
        QGuiApplication::clipboard()->setText(lines.join(QLatin1Char('\n')));
    });
    updateSources();
    showResults();
}

ChecksumDialog::~ChecksumDialog()
{
    if (m_cancelled)
        m_cancelled->store(true); // a running calculation stops and finds the dialog gone
}

void ChecksumDialog::updateSources()
{
    EditorAccess *editor = m_host.activeEditor();
    m_selection->setEnabled(editor && editor->hasSelection());
    m_text->setEnabled(editor != nullptr);
    if (editor && m_path->text().isEmpty())
        m_path->setText(QDir::toNativeSeparators(editor->filePath()));
    if (editor && editor->hasSelection())
        m_selection->setChecked(true);
    else if (editor && !editor->filePath().isEmpty())
        m_file->setChecked(true);
    else if (editor)
        m_text->setChecked(true);
    else
        m_file->setChecked(true);
}

QStringList ChecksumDialog::chosenAlgorithms() const
{
    QStringList ids;
    for (const auto &[id, box] : m_algorithms) {
        if (box->isChecked())
            ids << id;
    }
    return ids;
}

void ChecksumDialog::browse()
{
    const QString path = QFileDialog::getOpenFileName(this, tr("Choose a File"), QFileInfo(m_path->text()).absolutePath());
    if (!path.isEmpty()) {
        m_path->setText(QDir::toNativeSeparators(path));
        m_file->setChecked(true);
    }
}

void ChecksumDialog::startComparing(const QString &expected)
{
    if (!expected.isEmpty())
        m_expected->setText(expected);
    m_expected->setFocus();
}

void ChecksumDialog::calculate()
{
    if (m_running)
        return;
    const QStringList ids = chosenAlgorithms();
    if (ids.isEmpty()) {
        m_verdict->setText(tr("Choose at least one algorithm."));
        return;
    }
    m_host.setValue(QStringLiteral("algorithms"), ids);

    // What to read: a copy of the selection, a snapshot of the text, or the file.
    qint64 size = 0;
    std::function<QByteArray(qint64, qint64)> read;
    EditorAccess *editor = m_host.activeEditor();
    if (m_selection->isChecked() && editor) {
        auto bytes = std::make_shared<QByteArray>(editor->selectedBytes());
        size = bytes->size();
        read = [bytes](qint64 offset, qint64 length) { return bytes->mid(offset, length); };
    } else if (m_text->isChecked() && editor) {
        size = editor->size();
        read = editor->textReader();
    } else {
        auto file = std::make_shared<QFile>(QDir::fromNativeSeparators(m_path->text().trimmed()));
        if (!file->open(QIODevice::ReadOnly)) {
            m_verdict->setText(tr("Cannot open the file: %1").arg(file->errorString()));
            return;
        }
        size = file->size();
        file->moveToThread(nullptr); // read on the worker thread
        read = [file](qint64 offset, qint64 length) {
            if (!file->seek(offset))
                return QByteArray();
            return file->read(length);
        };
    }

    m_running = true;
    m_results.clear();
    showResults();
    m_verdict->setText(tr("Calculating..."));
    m_calculate->setEnabled(false);
    m_cancel->show();
    m_progress->setValue(0);
    m_progress->setVisible(size > kChunk);
    m_cancelled = std::make_shared<std::atomic_bool>(false);
    auto done = std::make_shared<std::atomic<qint64>>(0);

    QPointer<ChecksumDialog> self(this);
    QThreadPool::globalInstance()->start([self, ids, size, read, cancelled = m_cancelled, done] {
        QElapsedTimer sinceUpdate;
        sinceUpdate.start();
        const Checksums::Results results = Checksums::compute(ids, size, read, *cancelled, [&](qint64 bytes) {
            done->store(bytes);
            if (sinceUpdate.elapsed() >= 100) {
                sinceUpdate.restart();
                QMetaObject::invokeMethod(qApp, [self, done, size] {
                    if (self)
                        self->m_progress->setValue(int(1000.0 * double(done->load()) / double(std::max<qint64>(1, size))));
                });
            }
        });
        const bool wasCancelled = cancelled->load();
        QMetaObject::invokeMethod(qApp, [self, results, wasCancelled] {
            if (!self)
                return;
            self->m_running = false;
            self->m_results = results;
            self->m_calculate->setEnabled(true);
            self->m_cancel->hide();
            self->m_progress->hide();
            self->showResults();
            if (wasCancelled)
                self->m_verdict->setText(tr("Cancelled."));
            emit self->finished();
        });
    });
}

void ChecksumDialog::cancel()
{
    if (m_cancelled)
        m_cancelled->store(true);
}

void ChecksumDialog::reject()
{
    cancel();
    QDialog::reject();
}

void ChecksumDialog::showResults()
{
    m_list->clear();
    for (const auto &[id, value] : m_results) {
        QString shown = m_uppercase->isChecked() && !Checksums::isCaseSensitive(id) ? value.toUpper() : value;
        if (value.isEmpty()) {
            // A program hash of something that is no PE program, or too little/uniform data for TLSH.
            shown = id == QLatin1String("imphash") || id == QLatin1String("rich") ? tr("(not a Windows program, or nothing to hash)")
                                                                                   : tr("(too little or too uniform data)");
        }
        auto *item = new QTreeWidgetItem(m_list, {Checksums::nameOf(id), shown});
        item->setData(0, Qt::UserRole, id);
        if (value.isEmpty())
            item->setForeground(1, m_list->palette().color(QPalette::PlaceholderText));
    }
    m_list->resizeColumnToContents(0);
    m_copyAll->setEnabled(!m_results.empty());
    compare();
}

void ChecksumDialog::compare()
{
    const QString expected = m_expected->text().trimmed();
    const QString matched = Checksums::match(expected, m_results);
    for (int i = 0; i < m_list->topLevelItemCount(); ++i) {
        QTreeWidgetItem *item = m_list->topLevelItem(i);
        const bool hit = !matched.isEmpty() && item->data(0, Qt::UserRole).toString() == matched;
        for (int column = 0; column < 2; ++column)
            item->setBackground(column, hit ? QColor(0xC8, 0xEE, 0xC8) : QBrush());
    }
    if (m_running)
        return;
    if (expected.isEmpty() || m_results.empty()) {
        m_verdict->setText(QString());
        m_verdict->setStyleSheet(QString());
    } else if (!matched.isEmpty()) {
        m_verdict->setText(tr("✔ Matches %1.").arg(Checksums::nameOf(matched)));
        m_verdict->setStyleSheet(QStringLiteral("color: %1; font-weight: bold;").arg(darkTheme(m_verdict) ? QStringLiteral("#7ED382") : QStringLiteral("#1E7B1E")));
    } else {
        m_verdict->setText(tr("✘ Matches none of the calculated checksums."));
        m_verdict->setStyleSheet(QStringLiteral("color: %1; font-weight: bold;").arg(darkTheme(m_verdict) ? QStringLiteral("#FF8076") : QStringLiteral("#C62828")));
    }
}

// ---------------------------------------------------------------- plugin

QString ChecksumPlugin::name() const
{
    return tr("Checksums");
}

QString ChecksumPlugin::description() const
{
    return tr("Tools → Checksums: CRC32, MD5, SHA-1, SHA-2, SHA-3 and BLAKE2 of the selection, the text or a file, "
              "and comparing with an expected value; imphash, Rich header hash, ssdeep and TLSH for analysing programs.");
}

void ChecksumPlugin::initialize(PluginHost &host)
{
    m_host = &host;
    connect(host.addToolAction({}, tr("&Checksums..."), QStringLiteral("open")), &QAction::triggered, this, [this] { open(false); });
    connect(host.addToolAction({}, tr("Co&mpare Checksum..."), QStringLiteral("compare")), &QAction::triggered, this, [this] { open(true); });

    // The command line (API 1.52): `wplus plugin run checksum [md5,sha256,...]`.
    CliCommand command;
    command.name = QStringLiteral("checksum");
    command.summary = QStringLiteral("Checksums of the active document's text (as in Tools > Checksums).");
    command.usage = QStringLiteral("algorithms, comma-separated (default sha256): ")
        + [] {
              QStringList ids;
              for (const Checksums::Algorithm &algorithm : Checksums::algorithms())
                  ids << algorithm.id;
              return ids.join(QLatin1Char(','));
          }();
    QPointer<ChecksumPlugin> self(this);
    command.run = [self](const QString &input, std::function<void(const QString &, const QString &)> done) {
        EditorAccess *editor = self && self->m_host ? self->m_host->activeEditor() : nullptr;
        if (!editor)
            return done({}, QStringLiteral("No document is open."));
        QStringList ids;
        for (const QString &part : input.split(QLatin1Char(','), Qt::SkipEmptyParts))
            ids << part.trimmed().toLower();
        if (ids.isEmpty())
            ids << QStringLiteral("sha256");
        for (const QString &id : ids) {
            const auto &all = Checksums::algorithms();
            if (std::none_of(all.begin(), all.end(), [&id](const Checksums::Algorithm &a) { return a.id == id; }))
                return done({}, QStringLiteral("Unknown algorithm \"%1\" (see \"wplus plugin list\").").arg(id));
        }
        const auto read = editor->textReader();
        const qint64 size = editor->size();
        QThreadPool::globalInstance()->start([ids, read, size, done] {
            const std::atomic_bool cancelled{false};
            const Checksums::Results results = Checksums::compute(ids, size, read, cancelled, {});
            QString text;
            for (const auto &[id, value] : results)
                text += id + QStringLiteral("  ") + value + QLatin1Char('\n');
            QMetaObject::invokeMethod(qApp, [done, text] { done(text, {}); });
        });
    };
    host.addCliCommand(command);
}

void ChecksumPlugin::shutdown()
{
    if (m_dialog)
        m_dialog->close();
    m_host = nullptr;
}

void ChecksumPlugin::open(bool compare)
{
    if (!m_host)
        return;
    if (!m_dialog)
        m_dialog = new ChecksumDialog(*m_host, m_host->window());
    m_dialog->show();
    m_dialog->raise();
    m_dialog->activateWindow();
    if (compare) {
        // A checksum in the clipboard is taken over.
        const QString clip = QGuiApplication::clipboard()->text().trimmed();
        static const QRegularExpression hex(QStringLiteral("[0-9A-Fa-f]{8,128}"));
        m_dialog->startComparing(clip.size() <= 300 && hex.match(clip).hasMatch() ? clip : QString());
        if (!m_dialog->isRunning() && m_dialog->results().empty())
            m_dialog->calculate();
    }
}

} // namespace wplus

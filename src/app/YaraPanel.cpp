#include "YaraPanel.h"

#include "core/Document.h"
#include "editor/EditorView.h"

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFontDatabase>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLocale>
#include <QPushButton>
#include <QSet>
#include <QStyle>
#include <QThreadPool>
#include <QToolButton>
#include <QTreeWidget>
#include <QVBoxLayout>

namespace wplus {

namespace {

enum Column { NameColumn, CountColumn, DataColumn };
enum Role { OffsetRole = Qt::UserRole, LengthRole, ProblemRole };
constexpr int kShownMatches = 1000; // per string
constexpr int kMaxRecent = 10;

QString hexOffset(qint64 offset)
{
    return QStringLiteral("0x") + QString::number(offset, 16).toUpper();
}

// The first bytes of a match: hex and the printable characters.
QString preview(const QByteArray &bytes, qint64 length)
{
    QString hex;
    QString text;
    for (char c : bytes) {
        const uchar b = uchar(c);
        hex += QString::number(b, 16).toUpper().rightJustified(2, QLatin1Char('0')) + QLatin1Char(' ');
        text += b >= 0x20 && b < 0x7F ? QChar(char16_t(b)) : QChar(u'.');
    }
    if (length > bytes.size()) {
        hex += QStringLiteral("… ");
        text += QStringLiteral("…");
    }
    return hex + QLatin1Char(' ') + text;
}

} // namespace

YaraPanel::YaraPanel(const QString &rulesFolder, QWidget *parent)
    : QWidget(parent)
    , m_folder(rulesFolder)
    , m_rules(new QComboBox(this))
    , m_browse(new QToolButton(this))
    , m_scan(new QPushButton(tr("&Scan"), this))
    , m_showAll(new QCheckBox(tr("Show rules that do &not match"), this))
    , m_highlight(new QPushButton(tr("&Highlight Matches"), this))
    , m_summary(new QLabel(this))
    , m_tree(new QTreeWidget(this))
{
    m_rules->setObjectName(QStringLiteral("yaraRules"));
    m_rules->setPlaceholderText(tr("Open a .yar file or choose one"));
    m_rules->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    m_rules->setMinimumContentsLength(12);
    m_browse->setText(QStringLiteral("…"));
    m_browse->setToolTip(tr("Choose a rules file"));
    m_scan->setObjectName(QStringLiteral("yaraScan"));
    m_scan->setToolTip(tr("Runs the rules over the current document"));
    m_showAll->setObjectName(QStringLiteral("yaraShowAll"));
    m_highlight->setObjectName(QStringLiteral("yaraHighlight"));
    m_highlight->setToolTip(tr("Highlights every match in the document in the fifth highlight color (Edit > Highlight removes them)"));
    m_highlight->setEnabled(false);
    m_summary->setWordWrap(true);
    m_summary->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_tree->setObjectName(QStringLiteral("yaraResults"));
    m_tree->setColumnCount(3);
    m_tree->setHeaderLabels({tr("Rule / string / offset"), tr("Matches / length"), tr("Data")});
    m_tree->setUniformRowHeights(true);
    m_tree->setToolTip(tr("Double-click a match to select it, a problem to go to it in the rules"));
    m_tree->header()->setSectionResizeMode(CountColumn, QHeaderView::ResizeToContents);
    m_tree->setColumnWidth(NameColumn, 200); // long problems would push the other columns away; see the tooltip
    m_tree->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));

    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(4, 4, 4, 4);
    auto *source = new QHBoxLayout;
    auto *label = new QLabel(tr("&Rules:"), this);
    label->setBuddy(m_rules);
    source->addWidget(label);
    source->addWidget(m_rules, 1);
    source->addWidget(m_browse);
    source->addWidget(m_scan);
    layout->addLayout(source);
    auto *options = new QHBoxLayout;
    options->addWidget(m_showAll);
    options->addStretch(1);
    options->addWidget(m_highlight);
    layout->addLayout(options);
    layout->addWidget(m_summary);
    layout->addWidget(m_tree, 1);

    connect(m_browse, &QToolButton::clicked, this, &YaraPanel::browse);
    connect(m_scan, &QPushButton::clicked, this, &YaraPanel::scan);
    connect(m_showAll, &QCheckBox::toggled, this, &YaraPanel::display);
    connect(m_highlight, &QPushButton::clicked, this, [this] {
        std::vector<std::pair<qint64, qint64>> ranges;
        for (const Yara::RuleResult &rule : m_result.rules) {
            if (!rule.matched)
                continue;
            for (const Yara::StringResult &s : rule.strings)
                for (const Yara::Match &m : s.matches)
                    ranges.emplace_back(m.offset, m.offset + m.length);
        }
        std::sort(ranges.begin(), ranges.end());
        ranges.erase(std::unique(ranges.begin(), ranges.end()), ranges.end());
        if (!ranges.empty())
            emit highlightRequested(ranges);
    });
    connect(m_tree, &QTreeWidget::itemActivated, this, [this](QTreeWidgetItem *item) {
        if (item->data(NameColumn, ProblemRole).isValid()) {
            emit ruleLocationRequested(m_scannedRules.view, m_scannedRules.path, item->data(NameColumn, ProblemRole).toLongLong());
            return;
        }
        if (item->data(NameColumn, OffsetRole).isValid())
            emit jumpRequested(item->data(NameColumn, OffsetRole).toLongLong(), item->data(NameColumn, LengthRole).toLongLong());
    });
    fillRules({});
}

YaraPanel::~YaraPanel()
{
    cancel();
}

void YaraPanel::cancel()
{
    if (m_cancel)
        *m_cancel = true;
    m_cancel.reset();
    ++m_generation;
    m_scanning = false;
}

void YaraPanel::setView(EditorView *view)
{
    if (view == m_view)
        return;
    cancel();
    m_view = view;
    m_result = {};
    m_problems.clear();
    m_tree->clear();
    m_highlight->setEnabled(false);
    m_summary->setText(view ? tr("Choose rules and click Scan.") : QString());
}

void YaraPanel::setRuleViews(const QList<EditorView *> &views)
{
    QList<QPointer<EditorView>> list;
    for (EditorView *view : views)
        list << view;
    if (list == m_ruleViews)
        return;
    const Source selected = currentSource();
    m_ruleViews = list;
    fillRules(selected);
}

void YaraPanel::selectRules(EditorView *view)
{
    if (!m_ruleViews.contains(view))
        m_ruleViews << view;
    fillRules({view, {}});
}

void YaraPanel::selectRulesFile(const QString &path)
{
    const QString file = QFileInfo(path).absoluteFilePath();
    m_recent.removeAll(file);
    m_recent.prepend(file);
    while (m_recent.size() > kMaxRecent)
        m_recent.removeLast();
    emit recentFilesChanged(m_recent);
    fillRules({nullptr, file});
}

void YaraPanel::setRecentFiles(const QStringList &files)
{
    m_recent = files.mid(0, kMaxRecent);
    fillRules(currentSource());
}

void YaraPanel::browse()
{
    const Source current = currentSource();
    const QString start = !current.path.isEmpty() ? QFileInfo(current.path).absolutePath() : m_folder;
    const QString path = QFileDialog::getOpenFileName(this, tr("YARA Rules"), start, tr("YARA rules (*.yar *.yara);;All files (*)"));
    if (!path.isEmpty())
        selectRulesFile(path);
}

YaraPanel::Source YaraPanel::currentSource() const
{
    const int index = m_rules->currentIndex();
    if (index < 0)
        return {};
    const QVariant view = m_rules->itemData(index, Qt::UserRole);
    if (view.isValid()) {
        const int i = view.toInt();
        return i >= 0 && i < m_ruleViews.size() ? Source{m_ruleViews[i], {}} : Source{};
    }
    return {nullptr, m_rules->itemData(index, Qt::UserRole + 1).toString()};
}

void YaraPanel::fillRules(const Source &select)
{
    const QSignalBlocker blocker(m_rules);
    m_rules->clear();
    QSet<QString> listed;
    int selectIndex = -1;
    for (int i = 0; i < m_ruleViews.size(); ++i) {
        EditorView *view = m_ruleViews[i];
        if (!view)
            continue;
        const QString path = view->document()->filePath();
        const QString name = path.isEmpty() ? tr("Unsaved rules") : QFileInfo(path).fileName();
        m_rules->addItem(tr("%1 (open)").arg(name), i);
        m_rules->setItemData(m_rules->count() - 1, path, Qt::ToolTipRole);
        if (!path.isEmpty())
            listed.insert(QFileInfo(path).absoluteFilePath());
        if (select.view && select.view == view)
            selectIndex = m_rules->count() - 1;
    }
    const auto addFile = [&](const QString &path, const QString &text) {
        if (listed.contains(path))
            return;
        listed.insert(path);
        m_rules->addItem(text);
        m_rules->setItemData(m_rules->count() - 1, path, Qt::UserRole + 1);
        m_rules->setItemData(m_rules->count() - 1, path, Qt::ToolTipRole);
        if (!select.view && select.path == path)
            selectIndex = m_rules->count() - 1;
    };
    for (const QString &path : std::as_const(m_recent))
        addFile(path, QFileInfo(path).fileName());
    if (!m_folder.isEmpty()) {
        const QFileInfoList files = QDir(m_folder).entryInfoList({QStringLiteral("*.yar"), QStringLiteral("*.yara")}, QDir::Files, QDir::Name);
        for (const QFileInfo &file : files)
            addFile(file.absoluteFilePath(), tr("%1 (rules folder)").arg(file.fileName()));
    }
    if (selectIndex < 0 && !select.view && !select.path.isEmpty()) {
        addFile(select.path, QFileInfo(select.path).fileName());
        selectIndex = m_rules->count() - 1;
    }
    m_rules->setCurrentIndex(selectIndex >= 0 ? selectIndex : (m_rules->count() > 0 ? 0 : -1));
}

void YaraPanel::scan()
{
    cancel();
    m_result = {};
    m_problems.clear();
    m_tree->clear();
    m_highlight->setEnabled(false);
    if (!m_view) {
        m_summary->setText(tr("No document."));
        return;
    }
    const Source source = currentSource();
    QByteArray text;
    QString folder;
    if (source.view) {
        const Document *rules = source.view->document();
        text = rules->read(0, std::min<qint64>(rules->size(), 16 * 1024 * 1024));
        if (!rules->filePath().isEmpty())
            folder = QFileInfo(rules->filePath()).absolutePath();
    } else if (!source.path.isEmpty()) {
        QFile file(source.path);
        if (!file.open(QIODevice::ReadOnly)) {
            m_summary->setText(tr("Cannot read %1: %2").arg(QDir::toNativeSeparators(source.path), file.errorString()));
            return;
        }
        text = file.read(16 * 1024 * 1024);
        folder = QFileInfo(source.path).absolutePath();
    } else {
        m_summary->setText(tr("Choose rules first: open a .yar file, put it into the rules folder or pick it with \"…\"."));
        return;
    }
    m_scannedRules = source;
    const Yara::CompileResult compiled = Yara::compile(text, folder.isEmpty() ? Yara::IncludeReader() : Yara::includeFromDirectory(folder));
    m_problems = compiled.problems;
    m_ruleCount = compiled.ruleCount;
    if (compiled.ruleCount == 0 || compiled.runnable == 0) {
        display();
        m_summary->setText(compiled.ruleCount == 0 ? tr("The rules file has no rules.") : tr("No rule can run: every rule has errors."));
        emit finished();
        return;
    }
    const Document *document = m_view->document();
    m_scanning = true;
    m_scannedSize = document->size();
    m_summary->setText(tr("Scanning..."));
    m_cancel = std::make_shared<std::atomic_bool>(false);
    const quint64 generation = m_generation;
    QPointer<YaraPanel> self(this);
    QThreadPool::globalInstance()->start([self, generation, cancel = m_cancel, rules = compiled.rules, text = document->snapshot()] {
        QElapsedTimer timer;
        timer.start();
        QElapsedTimer sinceReport;
        sinceReport.start();
        const auto progress = [&](int percent) {
            if (sinceReport.elapsed() < 300)
                return;
            sinceReport.restart();
            QMetaObject::invokeMethod(qApp, [self, generation, percent] {
                if (self && self->m_generation == generation)
                    self->m_summary->setText(tr("Scanning... %1%").arg(percent));
            });
        };
        auto result = std::make_shared<Yara::ScanResult>(
            Yara::scan(*rules, [&text](qint64 at, qint64 length) { return text.read(at, length); }, text.size(), cancel.get(), progress));
        const qint64 elapsed = timer.elapsed();
        QMetaObject::invokeMethod(qApp, [self, generation, result, elapsed] {
            if (!self || self->m_generation != generation || result->cancelled)
                return;
            self->m_scanning = false;
            self->m_cancel.reset();
            self->m_result = std::move(*result);
            self->m_elapsed = elapsed;
            self->display();
            emit self->finished();
        });
    });
}

void YaraPanel::display()
{
    m_tree->clear();
    // Problems of the rules and of the scan.
    if (!m_problems.isEmpty() || !m_result.problems.isEmpty()) {
        const bool errors = std::any_of(m_problems.begin(), m_problems.end(), [](const Yara::Problem &p) { return !p.warning; });
        auto *top = new QTreeWidgetItem(m_tree, {tr("Problems in the rules: %1").arg(m_problems.size() + m_result.problems.size())});
        top->setIcon(NameColumn, style()->standardIcon(errors ? QStyle::SP_MessageBoxCritical : QStyle::SP_MessageBoxWarning));
        for (const Yara::Problem &p : m_problems + m_result.problems) {
            auto *item = new QTreeWidgetItem(top, {tr("Line %1: %2").arg(p.line).arg(p.message)});
            item->setIcon(NameColumn, style()->standardIcon(p.warning ? QStyle::SP_MessageBoxWarning : QStyle::SP_MessageBoxCritical));
            item->setToolTip(NameColumn, p.message);
            item->setData(NameColumn, ProblemRole, p.offset);
        }
        top->setExpanded(errors);
    }
    int matched = 0;
    for (const Yara::RuleResult &rule : m_result.rules) {
        if (rule.matched)
            ++matched;
        if (rule.matched || m_showAll->isChecked())
            addRuleItem(rule);
    }
    m_highlight->setEnabled(matched > 0);
    if (m_result.rules.isEmpty() && m_scanning)
        return;
    if (!m_result.rules.isEmpty() || m_elapsed > 0) {
        m_summary->setText(tr("%1 of %2 rules match (%3 in %4 s).")
                               .arg(matched)
                               .arg(m_result.rules.size())
                               .arg(QLocale().formattedDataSize(m_scannedSize))
                               .arg(QLocale().toString(double(m_elapsed) / 1000.0, 'f', 2)));
    }
}

void YaraPanel::addRuleItem(const Yara::RuleResult &rule)
{
    qint64 total = 0;
    for (const Yara::StringResult &s : rule.strings)
        total += s.matches.size();
    QString name = rule.name;
    if (!rule.tags.isEmpty())
        name += QStringLiteral("  [") + rule.tags.join(QStringLiteral(", ")) + QLatin1Char(']');
    auto *item = new QTreeWidgetItem(m_tree, {name, QLocale().toString(total)});
    QStringList tip;
    for (const auto &[key, value] : rule.meta)
        tip << QStringLiteral("%1: %2").arg(key, value);
    tip << tr("Line %1 of the rules").arg(rule.line);
    item->setToolTip(NameColumn, tip.join(QLatin1Char('\n')));
    QFont font = item->font(NameColumn);
    font.setBold(rule.matched);
    item->setFont(NameColumn, font);
    if (!rule.matched) {
        item->setForeground(NameColumn, palette().brush(QPalette::Disabled, QPalette::Text));
        item->setText(DataColumn, tr("does not match"));
    }
    const Document *document = m_view ? m_view->document() : nullptr;
    bool first = true;
    for (const Yara::StringResult &s : rule.strings) {
        auto *string = new QTreeWidgetItem(item, {s.id, QLocale().toString(s.matches.size()) + (s.truncated ? QStringLiteral("+") : QString())});
        string->setExpanded(rule.matched && total <= 50);
        for (int i = 0; i < s.matches.size() && i < kShownMatches; ++i) {
            const Yara::Match &m = s.matches[i];
            auto *row = new QTreeWidgetItem(string, {hexOffset(m.offset), QLocale().toString(m.length)});
            row->setData(NameColumn, OffsetRole, m.offset);
            row->setData(NameColumn, LengthRole, m.length);
            if (document)
                row->setText(DataColumn, preview(document->read(m.offset, std::min<qint64>(m.length, 16)), m.length));
            if (i == 0) {
                string->setData(NameColumn, OffsetRole, m.offset);
                string->setData(NameColumn, LengthRole, m.length);
                if (first) {
                    item->setData(NameColumn, OffsetRole, m.offset);
                    item->setData(NameColumn, LengthRole, m.length);
                    first = false;
                }
            }
        }
        if (s.matches.size() > kShownMatches)
            new QTreeWidgetItem(string, {tr("… %L1 more").arg(s.matches.size() - kShownMatches)});
    }
    item->setExpanded(rule.matched && total <= 50);
}

} // namespace wplus

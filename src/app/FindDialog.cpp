#include "FindDialog.h"
#include "UiColors.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QFileDialog>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QRadioButton>
#include <QSettings>
#include <QTabBar>
#include <QVBoxLayout>

namespace wplus {

namespace {

constexpr int kHistorySize = 20;

QComboBox *historyBox(const QString &objectName, QWidget *parent)
{
    auto *box = new QComboBox(parent);
    box->setObjectName(objectName);
    box->setEditable(true);
    box->setInsertPolicy(QComboBox::NoInsert);
    box->setMaxCount(kHistorySize);
    box->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    box->setMinimumContentsLength(30);
    return box;
}

// Moves the current text of an editable combo box to the top of its history.
void remember(QComboBox *box)
{
    const QString text = box->currentText();
    if (text.isEmpty())
        return;
    const int existing = box->findText(text, Qt::MatchExactly | Qt::MatchCaseSensitive);
    if (existing >= 0)
        box->removeItem(existing);
    box->insertItem(0, text);
    box->setCurrentIndex(0);
}

QStringList items(const QComboBox *box)
{
    QStringList list;
    for (int i = 0; i < box->count(); ++i)
        list << box->itemText(i);
    return list;
}

} // namespace

FindDialog::FindDialog(QSettings &storage, QWidget *parent)
    : QDialog(parent)
    , m_storage(storage)
    , m_tabs(new QTabBar(this))
    , m_find(historyBox(QStringLiteral("findText"), this))
    , m_replaceLabel(new QLabel(tr("Replace &with:"), this))
    , m_replace(historyBox(QStringLiteral("replaceText"), this))
    , m_directoryLabel(new QLabel(tr("&Directory:"), this))
    , m_directory(historyBox(QStringLiteral("directory"), this))
    , m_browse(new QPushButton(QStringLiteral("..."), this))
    , m_filtersLabel(new QLabel(tr("F&ilters:"), this))
    , m_filters(historyBox(QStringLiteral("filters"), this))
    , m_normal(new QRadioButton(tr("Nor&mal"), this))
    , m_extended(new QRadioButton(tr("E&xtended (\\n, \\r, \\t, \\0, \\x..)"), this))
    , m_regex(new QRadioButton(tr("Re&gular expression"), this))
    , m_hex(new QRadioButton(tr("&Hex bytes (?? = any byte)"), this))
    , m_structure(new QRadioButton(tr("&Structure path (JSONPath, XPath)"), this))
    , m_matchCase(new QCheckBox(tr("Match &case"), this))
    , m_wholeWord(new QCheckBox(tr("Match whole word &only"), this))
    , m_wrapAround(new QCheckBox(tr("Wrap aro&und"), this))
    , m_recursive(new QCheckBox(tr("In all su&b-folders"), this))
    , m_skipBinary(new QCheckBox(tr("Skip binary files"), this))
    , m_findNext(new QPushButton(tr("Find &Next"), this))
    , m_findPrevious(new QPushButton(tr("Find &Previous"), this))
    , m_count(new QPushButton(tr("Coun&t"), this))
    , m_findAll(new QPushButton(tr("Find All in Current &Document"), this))
    , m_bookmarkAll(new QPushButton(tr("&Bookmark Lines"), this))
    , m_replaceOne(new QPushButton(tr("&Replace"), this))
    , m_replaceAll(new QPushButton(tr("Replace &All"), this))
    , m_findInFiles(new QPushButton(tr("Find &All"), this))
    , m_replaceInFiles(new QPushButton(tr("Replace in &Files"), this))
    , m_cancel(new QPushButton(tr("Cancel Search"), this))
    , m_status(new QLabel(this))
{
    setWindowTitle(tr("Find"));
    m_tabs->addTab(tr("Find"));
    m_tabs->addTab(tr("Replace"));
    m_tabs->addTab(tr("Find in Files"));
    m_tabs->setExpanding(false);
    connect(m_tabs, &QTabBar::currentChanged, this, &FindDialog::updateForTab);

    for (auto [widget, name] : {std::pair<QWidget *, const char *>{m_normal, "modeNormal"}, {m_extended, "modeExtended"},
                                {m_regex, "modeRegex"}, {m_hex, "modeHex"}, {m_structure, "modeStructure"}, {m_matchCase, "matchCase"}, {m_wholeWord, "wholeWord"},
                                {m_wrapAround, "wrapAround"}, {m_recursive, "recursive"}, {m_skipBinary, "skipBinary"},
                                {m_findNext, "findNext"}, {m_findPrevious, "findPrevious"}, {m_count, "count"},
                                {m_findAll, "findAll"}, {m_bookmarkAll, "bookmarkAll"}, {m_replaceOne, "replace"}, {m_replaceAll, "replaceAll"},
                                {m_findInFiles, "findInFiles"}, {m_replaceInFiles, "replaceInFiles"}, {m_cancel, "cancel"},
                                {m_status, "status"}})
        widget->setObjectName(QString::fromLatin1(name));

    auto *findLabel = new QLabel(tr("&Find what:"), this);
    findLabel->setBuddy(m_find);
    m_replaceLabel->setBuddy(m_replace);
    m_directoryLabel->setBuddy(m_directory);
    m_filtersLabel->setBuddy(m_filters);
    m_browse->setFixedWidth(32);
    connect(m_browse, &QPushButton::clicked, this, [this] {
        const QString directory = QFileDialog::getExistingDirectory(this, tr("Directory"), m_directory->currentText());
        if (!directory.isEmpty())
            m_directory->setCurrentText(QDir::toNativeSeparators(directory));
    });

    auto *inputs = new QGridLayout;
    inputs->addWidget(findLabel, 0, 0);
    inputs->addWidget(m_find, 0, 1, 1, 2);
    inputs->addWidget(m_replaceLabel, 1, 0);
    inputs->addWidget(m_replace, 1, 1, 1, 2);
    inputs->addWidget(m_directoryLabel, 2, 0);
    inputs->addWidget(m_directory, 2, 1);
    inputs->addWidget(m_browse, 2, 2);
    inputs->addWidget(m_filtersLabel, 3, 0);
    inputs->addWidget(m_filters, 3, 1, 1, 2);

    auto *mode = new QGroupBox(tr("Search mode"), this);
    auto *modeLayout = new QVBoxLayout(mode);
    for (QWidget *widget : {m_normal, m_extended, m_regex, m_hex, m_structure})
        modeLayout->addWidget(widget);
    m_structure->setToolTip(tr("Finds the values a path leads to, in JSON, YAML and INI files with JSONPath "
                               "($.users[*].name, $..id, $.users[?(@.age > 30)]), in XML and HTML with XPath "
                               "(//user/@id, //item[price > 10])."));
    for (QRadioButton *button : {m_hex, m_structure})
        connect(button, &QRadioButton::toggled, this, &FindDialog::updateForMode);

    auto *options = new QGroupBox(tr("Options"), this);
    auto *optionsLayout = new QVBoxLayout(options);
    for (QWidget *widget : {m_matchCase, m_wholeWord, m_wrapAround, m_recursive, m_skipBinary})
        optionsLayout->addWidget(widget);

    auto *groups = new QHBoxLayout;
    groups->addWidget(mode);
    groups->addWidget(options);

    auto *left = new QVBoxLayout;
    left->addLayout(inputs);
    left->addLayout(groups);
    left->addStretch();

    auto *buttons = new QVBoxLayout;
    m_bookmarkAll->setToolTip(tr("Sets a bookmark on every line with a match"));
    m_replaceInFiles->setToolTip(tr("Replaces every match in the files of the folder: open documents in w+ (to be saved), "
                                    "the others on disk"));
    for (QPushButton *button : {m_findNext, m_findPrevious, m_count, m_findAll, m_bookmarkAll, m_replaceOne, m_replaceAll,
                                m_findInFiles, m_replaceInFiles, m_cancel})
        buttons->addWidget(button);
    auto *close = new QPushButton(tr("Close"), this);
    connect(close, &QPushButton::clicked, this, &QDialog::close);
    buttons->addWidget(close);
    buttons->addStretch();

    auto *body = new QHBoxLayout;
    body->addLayout(left, 1);
    body->addLayout(buttons);

    m_status->setWordWrap(true);
    auto *layout = new QVBoxLayout(this);
    layout->addWidget(m_tabs);
    layout->addLayout(body);
    layout->addWidget(m_status);

    connect(m_findNext, &QPushButton::clicked, this, [this] { emit findNextRequested(true); });
    connect(m_findPrevious, &QPushButton::clicked, this, [this] { emit findNextRequested(false); });
    connect(m_count, &QPushButton::clicked, this, &FindDialog::countRequested);
    connect(m_findAll, &QPushButton::clicked, this, &FindDialog::findAllRequested);
    connect(m_bookmarkAll, &QPushButton::clicked, this, &FindDialog::bookmarkAllRequested);
    connect(m_replaceOne, &QPushButton::clicked, this, &FindDialog::replaceRequested);
    connect(m_replaceAll, &QPushButton::clicked, this, &FindDialog::replaceAllRequested);
    connect(m_findInFiles, &QPushButton::clicked, this, &FindDialog::findInFilesRequested);
    connect(m_replaceInFiles, &QPushButton::clicked, this, &FindDialog::replaceInFilesRequested);
    connect(m_cancel, &QPushButton::clicked, this, &FindDialog::cancelRequested);
    connect(this, &QDialog::finished, this, &FindDialog::saveState);

    loadState();
    setSearchRunning(false);
    updateForTab();
}

void FindDialog::showTab(Tab tab, const QString &searchText)
{
    m_tabs->setCurrentIndex(int(tab));
    // Set on every show, so it follows a change of the icon theme.
    setWindowIcon(QIcon::fromTheme(QStringLiteral("edit-find"))); // same icon as the Find action
    if (!searchText.isEmpty())
        m_find->setCurrentText(searchText);
    setStatus({});
    show();
    raise();
    activateWindow();
    m_find->setFocus();
    m_find->lineEdit()->selectAll();
}

FindDialog::Tab FindDialog::currentTab() const
{
    return Tab(m_tabs->currentIndex());
}

void FindDialog::updateForTab()
{
    const Tab tab = currentTab();
    const bool replace = tab == Tab::Replace;
    const bool files = tab == Tab::FindInFiles;
    m_replaceLabel->setVisible(replace || files); // Find in Files can replace too
    m_replace->setVisible(replace || files);
    for (QWidget *widget : std::initializer_list<QWidget *>{m_directoryLabel, m_directory, m_browse, m_filtersLabel,
                                                            m_filters, m_recursive, m_skipBinary, m_findInFiles,
                                                            m_replaceInFiles})
        widget->setVisible(files);
    m_wrapAround->setVisible(!files);
    m_findNext->setVisible(!files);
    m_findPrevious->setVisible(tab == Tab::Find);
    m_count->setVisible(tab == Tab::Find);
    m_findAll->setVisible(tab == Tab::Find);
    m_bookmarkAll->setVisible(tab == Tab::Find);
    m_replaceOne->setVisible(replace);
    m_replaceAll->setVisible(replace);
    (files ? m_findInFiles : m_findNext)->setDefault(true);
    setWindowTitle(m_tabs->tabText(int(tab)).remove(QLatin1Char('&')));
    updateForMode();

    // Fit the height to the visible controls, so the dialog also shrinks again
    // when going back to a tab with fewer of them. The width stays as the user set it.
    layout()->activate();
    resize(std::max(width(), minimumSizeHint().width()), sizeHint().height());
}

void FindDialog::updateForMode()
{
    // Bytes have no case and no words; a structure path has neither, and it cannot replace
    // or search files (only the open document has a structure tree).
    const bool hex = m_hex->isChecked();
    const bool structure = m_structure->isChecked();
    m_matchCase->setEnabled(!hex && !structure);
    m_wholeWord->setEnabled(!hex && !structure);
    m_skipBinary->setEnabled(!hex); // a byte pattern searches binary files too
    m_replaceOne->setEnabled(!structure);
    m_replaceAll->setEnabled(!structure);
    m_findInFiles->setEnabled(!structure && !m_cancel->isVisible());
    m_replaceInFiles->setEnabled(!structure && !m_cancel->isVisible());
    m_find->lineEdit()->setPlaceholderText(structure ? QStringLiteral("$.users[*].name    //user/@id") : QString());
}

SearchQuery FindDialog::query() const
{
    SearchQuery query;
    query.pattern = m_find->currentText();
    query.mode = m_regex->isChecked()      ? SearchQuery::Mode::Regex
                 : m_extended->isChecked() ? SearchQuery::Mode::Extended
                 : m_hex->isChecked()      ? SearchQuery::Mode::Hex
                 : m_structure->isChecked() ? SearchQuery::Mode::Structure
                                           : SearchQuery::Mode::Normal;
    query.matchCase = m_matchCase->isChecked();
    query.wholeWord = m_wholeWord->isChecked();
    return query;
}

QString FindDialog::replaceText() const
{
    return m_replace->currentText();
}

bool FindDialog::wrapAround() const
{
    return m_wrapAround->isChecked();
}

SearchJob::FileOptions FindDialog::fileOptions() const
{
    SearchJob::FileOptions options;
    options.directory = QDir::fromNativeSeparators(m_directory->currentText().trimmed());
    options.filters = m_filters->currentText().trimmed();
    options.recursive = m_recursive->isChecked();
    options.skipBinaryFiles = m_skipBinary->isChecked() && !m_hex->isChecked(); // byte patterns look for binaries
    return options;
}

void FindDialog::setStatus(const QString &text, bool isError)
{
    m_status->setText(text);
    m_status->setStyleSheet(isError ? errorStyle(m_status) : QString());
}

void FindDialog::setSearchRunning(bool running)
{
    m_cancel->setVisible(running);
    m_findInFiles->setEnabled(!running && !m_structure->isChecked());
    m_replaceInFiles->setEnabled(!running && !m_structure->isChecked());
}

void FindDialog::rememberInputs()
{
    remember(m_find);
    if (currentTab() == Tab::Replace)
        remember(m_replace);
    if (currentTab() == Tab::FindInFiles) {
        remember(m_directory);
        remember(m_filters);
    }
    saveState();
}

void FindDialog::setSearchText(const QString &text)
{
    m_find->setCurrentText(text);
}

void FindDialog::setReplaceText(const QString &text)
{
    m_replace->setCurrentText(text);
}

void FindDialog::setMode(SearchQuery::Mode mode)
{
    (mode == SearchQuery::Mode::Regex      ? m_regex
     : mode == SearchQuery::Mode::Extended ? m_extended
     : mode == SearchQuery::Mode::Hex      ? m_hex
     : mode == SearchQuery::Mode::Structure ? m_structure
                                           : m_normal)
        ->setChecked(true);
}

void FindDialog::setOptions(SearchQuery::Mode mode, bool matchCase, bool wholeWord, bool wrapAround)
{
    setMode(mode);
    m_matchCase->setChecked(matchCase);
    m_wholeWord->setChecked(wholeWord);
    m_wrapAround->setChecked(wrapAround);
}

void FindDialog::setDirectory(const QString &directory)
{
    m_directory->setCurrentText(QDir::toNativeSeparators(directory));
}

void FindDialog::setHistorySize(int size)
{
    for (QComboBox *box : {m_find, m_replace, m_directory, m_filters})
        box->setMaxCount(std::max(1, size));
}

void FindDialog::loadState()
{
    QSettings &s = m_storage;
    m_find->addItems(s.value(QStringLiteral("search/findHistory")).toStringList());
    m_replace->addItems(s.value(QStringLiteral("search/replaceHistory")).toStringList());
    m_directory->addItems(s.value(QStringLiteral("search/directoryHistory")).toStringList());
    m_filters->addItems(s.value(QStringLiteral("search/filterHistory"), QStringList{QStringLiteral("*.*")}).toStringList());
    for (QComboBox *box : {m_find, m_replace})
        box->setCurrentText(QString());
    setMode(SearchQuery::Mode(s.value(QStringLiteral("search/mode"), 0).toInt()));
    m_matchCase->setChecked(s.value(QStringLiteral("search/matchCase"), false).toBool());
    m_wholeWord->setChecked(s.value(QStringLiteral("search/wholeWord"), false).toBool());
    m_wrapAround->setChecked(s.value(QStringLiteral("search/wrapAround"), true).toBool());
    m_recursive->setChecked(s.value(QStringLiteral("search/recursive"), true).toBool());
    m_skipBinary->setChecked(s.value(QStringLiteral("search/skipBinary"), true).toBool());
}

void FindDialog::saveState() const
{
    QSettings &s = m_storage;
    s.setValue(QStringLiteral("search/findHistory"), items(m_find));
    s.setValue(QStringLiteral("search/replaceHistory"), items(m_replace));
    s.setValue(QStringLiteral("search/directoryHistory"), items(m_directory));
    s.setValue(QStringLiteral("search/filterHistory"), items(m_filters));
    s.setValue(QStringLiteral("search/mode"), int(query().mode));
    s.setValue(QStringLiteral("search/matchCase"), m_matchCase->isChecked());
    s.setValue(QStringLiteral("search/wholeWord"), m_wholeWord->isChecked());
    s.setValue(QStringLiteral("search/wrapAround"), m_wrapAround->isChecked());
    s.setValue(QStringLiteral("search/recursive"), m_recursive->isChecked());
    s.setValue(QStringLiteral("search/skipBinary"), m_skipBinary->isChecked());
}

} // namespace wplus

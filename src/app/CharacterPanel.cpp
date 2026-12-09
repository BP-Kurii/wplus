#include "CharacterPanel.h"

#include <QComboBox>
#include <QHeaderView>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QRegularExpression>
#include <QTabWidget>
#include <QTableWidget>
#include <QVBoxLayout>

#include <array>

namespace wplus {

namespace {

constexpr int kGridColumns = 16;
constexpr int kCodePointRole = Qt::UserRole + 1;

struct Block
{
    const char *name;
    char32_t first;
    char32_t last;
};

// The blocks offered; names are translated in the combo box.
const Block kBlocks[] = {
    {QT_TRANSLATE_NOOP("wplus::CharacterPanel", "Latin-1 Supplement"), 0x00A0, 0x00FF},
    {QT_TRANSLATE_NOOP("wplus::CharacterPanel", "Latin Extended-A"), 0x0100, 0x017F},
    {QT_TRANSLATE_NOOP("wplus::CharacterPanel", "Greek"), 0x0370, 0x03FF},
    {QT_TRANSLATE_NOOP("wplus::CharacterPanel", "Cyrillic"), 0x0400, 0x04FF},
    {QT_TRANSLATE_NOOP("wplus::CharacterPanel", "General Punctuation"), 0x2000, 0x206F},
    {QT_TRANSLATE_NOOP("wplus::CharacterPanel", "Superscripts and Subscripts"), 0x2070, 0x209F},
    {QT_TRANSLATE_NOOP("wplus::CharacterPanel", "Currency Symbols"), 0x20A0, 0x20CF},
    {QT_TRANSLATE_NOOP("wplus::CharacterPanel", "Letterlike Symbols"), 0x2100, 0x214F},
    {QT_TRANSLATE_NOOP("wplus::CharacterPanel", "Number Forms"), 0x2150, 0x218F},
    {QT_TRANSLATE_NOOP("wplus::CharacterPanel", "Arrows"), 0x2190, 0x21FF},
    {QT_TRANSLATE_NOOP("wplus::CharacterPanel", "Mathematical Operators"), 0x2200, 0x22FF},
    {QT_TRANSLATE_NOOP("wplus::CharacterPanel", "Miscellaneous Technical"), 0x2300, 0x23FF},
    {QT_TRANSLATE_NOOP("wplus::CharacterPanel", "Box Drawing"), 0x2500, 0x257F},
    {QT_TRANSLATE_NOOP("wplus::CharacterPanel", "Block Elements"), 0x2580, 0x259F},
    {QT_TRANSLATE_NOOP("wplus::CharacterPanel", "Geometric Shapes"), 0x25A0, 0x25FF},
    {QT_TRANSLATE_NOOP("wplus::CharacterPanel", "Miscellaneous Symbols"), 0x2600, 0x26FF},
    {QT_TRANSLATE_NOOP("wplus::CharacterPanel", "Dingbats"), 0x2700, 0x27BF},
    {QT_TRANSLATE_NOOP("wplus::CharacterPanel", "Emoticons"), 0x1F600, 0x1F64F},
    {QT_TRANSLATE_NOOP("wplus::CharacterPanel", "Symbols and Pictographs"), 0x1F300, 0x1F5FF},
};

const char *const kControlNames[33] = {"NUL", "SOH", "STX", "ETX", "EOT", "ENQ", "ACK", "BEL", "BS",  "HT", "LF",
                                       "VT",  "FF",  "CR",  "SO",  "SI",  "DLE", "DC1", "DC2", "DC3", "DC4", "NAK",
                                       "SYN", "ETB", "CAN", "EM",  "SUB", "ESC", "FS",  "GS",  "RS",  "US",  "SP"};

// HTML entities of Latin-1 (160-255) and a few common ones.
const std::array<const char *, 96> kLatin1Entities = {
    "nbsp",   "iexcl",  "cent",   "pound",  "curren", "yen",    "brvbar", "sect",   "uml",    "copy",   "ordf",
    "laquo",  "not",    "shy",    "reg",    "macr",   "deg",    "plusmn", "sup2",   "sup3",   "acute",  "micro",
    "para",   "middot", "cedil",  "sup1",   "ordm",   "raquo",  "frac14", "frac12", "frac34", "iquest", "Agrave",
    "Aacute", "Acirc",  "Atilde", "Auml",   "Aring",  "AElig",  "Ccedil", "Egrave", "Eacute", "Ecirc",  "Euml",
    "Igrave", "Iacute", "Icirc",  "Iuml",   "ETH",    "Ntilde", "Ograve", "Oacute", "Ocirc",  "Otilde", "Ouml",
    "times",  "Oslash", "Ugrave", "Uacute", "Ucirc",  "Uuml",   "Yacute", "THORN",  "szlig",  "agrave", "aacute",
    "acirc",  "atilde", "auml",   "aring",  "aelig",  "ccedil", "egrave", "eacute", "ecirc",  "euml",   "igrave",
    "iacute", "icirc",  "iuml",   "eth",    "ntilde", "ograve", "oacute", "ocirc",  "otilde", "ouml",   "divide",
    "oslash", "ugrave", "uacute", "ucirc",  "uuml",   "yacute", "thorn",  "yuml"};

const std::pair<char32_t, const char *> kOtherEntities[] = {
    {34, "quot"},    {38, "amp"},     {39, "apos"},    {60, "lt"},      {62, "gt"},      {8211, "ndash"},
    {8212, "mdash"}, {8216, "lsquo"}, {8217, "rsquo"}, {8220, "ldquo"}, {8221, "rdquo"}, {8226, "bull"},
    {8230, "hellip"}, {8364, "euro"}, {8482, "trade"}, {8592, "larr"}, {8593, "uarr"},   {8594, "rarr"},
    {8595, "darr"},  {8596, "harr"},  {8734, "infin"}, {8800, "ne"},    {8804, "le"},    {8805, "ge"}};

QString fromCodePoint(char32_t codePoint)
{
    return QString::fromUcs4(&codePoint, 1);
}

} // namespace

CharacterPanel::CharacterPanel(QWidget *parent)
    : QWidget(parent)
    , m_tabs(new QTabWidget(this))
    , m_codePage(new QTableWidget(256, 5, this))
    , m_blocks(new QComboBox(this))
    , m_search(new QLineEdit(this))
    , m_grid(new QTableWidget(this))
    , m_info(new QLabel(this))
{
    m_codePage->setObjectName(QStringLiteral("codePageTable"));
    m_grid->setObjectName(QStringLiteral("unicodeGrid"));
    m_blocks->setObjectName(QStringLiteral("unicodeBlocks"));
    m_search->setObjectName(QStringLiteral("characterSearch"));

    // 0-255 of the code page.
    m_codePage->setHorizontalHeaderLabels({tr("Dec"), tr("Hex"), tr("Char"), tr("Name"), tr("HTML")});
    m_codePage->verticalHeader()->hide();
    m_codePage->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_codePage->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_codePage->setSelectionMode(QAbstractItemView::SingleSelection);
    m_codePage->horizontalHeader()->setStretchLastSection(true);
    m_codePage->setTextElideMode(Qt::ElideNone);
    m_codePage->verticalHeader()->setDefaultSectionSize(m_codePage->fontMetrics().height() + 4);
    m_codePage->setToolTip(tr("Double-click inserts the character"));

    // Unicode blocks.
    auto *unicode = new QWidget(this);
    for (const Block &block : kBlocks)
        m_blocks->addItem(QStringLiteral("%1 (U+%2)").arg(tr(block.name),
                                                           QStringLiteral("%1").arg(quint32(block.first), 4, 16, QLatin1Char('0')).toUpper()));
    m_search->setPlaceholderText(tr("U+20AC, &euro; or a character"));
    m_search->setClearButtonEnabled(true);
    m_grid->setColumnCount(kGridColumns);
    m_grid->horizontalHeader()->hide();
    m_grid->verticalHeader()->hide();
    m_grid->horizontalHeader()->setMinimumSectionSize(12);
    m_grid->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_grid->verticalHeader()->setSectionResizeMode(QHeaderView::Fixed);
    m_grid->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
    m_grid->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_grid->setSelectionMode(QAbstractItemView::SingleSelection);
    QFont gridFont = font();
    gridFont.setPointSizeF(gridFont.pointSizeF() * 1.4);
    m_grid->setFont(gridFont);
    m_grid->verticalHeader()->setDefaultSectionSize(QFontMetrics(gridFont).height() + 8);
    m_info->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_info->setTextFormat(Qt::PlainText); // "&rarr;" must stay as it is
    auto *unicodeLayout = new QVBoxLayout(unicode);
    unicodeLayout->setContentsMargins(0, 4, 0, 0);
    auto *top = new QHBoxLayout;
    top->addWidget(m_blocks, 1);
    top->addWidget(m_search, 1);
    unicodeLayout->addLayout(top);
    unicodeLayout->addWidget(m_grid, 1);
    unicodeLayout->addWidget(m_info);

    m_tabs->addTab(m_codePage, tr("&Code Page"));
    m_tabs->addTab(unicode, tr("&Unicode"));
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(4, 4, 4, 4);
    layout->addWidget(m_tabs);

    const auto insertFrom = [this](QTableWidget *table) {
        if (const QTableWidgetItem *item = table->currentItem(); item && item->data(kCodePointRole).isValid())
            emit insertRequested(fromCodePoint(char32_t(item->data(kCodePointRole).toUInt())));
    };
    connect(m_codePage, &QTableWidget::itemActivated, this, [this, insertFrom] { insertFrom(m_codePage); });
    connect(m_grid, &QTableWidget::itemActivated, this, [this, insertFrom] { insertFrom(m_grid); });
    connect(m_blocks, &QComboBox::activated, this, &CharacterPanel::showBlock);
    connect(m_search, &QLineEdit::textEdited, this, [this](const QString &text) {
        if (!text.trimmed().isEmpty())
            find(text);
    });
    connect(m_grid, &QTableWidget::currentItemChanged, this, [this](QTableWidgetItem *item) {
        m_info->setText(item && item->data(kCodePointRole).isValid() ? describe(char32_t(item->data(kCodePointRole).toUInt()))
                                                                    : QString());
    });

    fillCodePage();
    showBlock(0);
}

QString CharacterPanel::controlName(char32_t codePoint)
{
    if (codePoint <= 32)
        return QString::fromLatin1(kControlNames[codePoint]);
    if (codePoint == 127)
        return QStringLiteral("DEL");
    return {};
}

QString CharacterPanel::htmlEntity(char32_t codePoint)
{
    if (codePoint >= 160 && codePoint <= 255)
        return QStringLiteral("&%1;").arg(QString::fromLatin1(kLatin1Entities[codePoint - 160]));
    for (const auto &[value, name] : kOtherEntities) {
        if (value == codePoint)
            return QStringLiteral("&%1;").arg(QString::fromLatin1(name));
    }
    return QStringLiteral("&#%1;").arg(quint32(codePoint));
}

char32_t CharacterPanel::parseCodePoint(const QString &input)
{
    const QString text = input.trimmed();
    if (text.isEmpty())
        return 0;
    static const QRegularExpression hexCode(QStringLiteral("^(?:[Uu]\\+|0[xX]|\\\\[uU])?([0-9A-Fa-f]{2,6})$"));
    static const QRegularExpression decimal(QStringLiteral("^&?#([0-9]{1,7});?$"));
    static const QRegularExpression entity(QStringLiteral("^&?([A-Za-z][A-Za-z0-9]{1,8});?$"));
    if (const auto m = decimal.match(text); m.hasMatch())
        return char32_t(m.captured(1).toUInt());
    if (const auto m = hexCode.match(text); m.hasMatch() && text.size() > 1)
        return char32_t(m.captured(1).toUInt(nullptr, 16));
    if (const auto m = entity.match(text); m.hasMatch() && text.startsWith(QLatin1Char('&'))) {
        const QString name = m.captured(1);
        for (int i = 0; i < int(kLatin1Entities.size()); ++i) {
            if (name == QLatin1String(kLatin1Entities[size_t(i)]))
                return char32_t(160 + i);
        }
        for (const auto &[value, entityName] : kOtherEntities) {
            if (name == QLatin1String(entityName))
                return value;
        }
        return 0;
    }
    // The character itself (one code point).
    const QList<uint> ucs4 = text.toUcs4();
    return ucs4.size() == 1 ? char32_t(ucs4.front()) : 0;
}

QString CharacterPanel::describe(char32_t codePoint)
{
    return QStringLiteral("U+%1   %2   %3   %4")
        .arg(quint32(codePoint), 4, 16, QLatin1Char('0'))
        .toUpper()
        .arg(fromCodePoint(codePoint), tr("decimal %1").arg(quint32(codePoint)), htmlEntity(codePoint));
}

void CharacterPanel::setEncoding(Encoding encoding)
{
    encoding = internalEncoding(encoding);
    if (encoding == m_encoding)
        return;
    m_encoding = encoding;
    fillCodePage();
}

void CharacterPanel::fillCodePage()
{
    const bool singleByte = m_encoding != Encoding::Utf8;
    for (int byte = 0; byte < 256; ++byte) {
        // UTF-8 documents: the first 256 code points (bytes 128-255 alone are no characters there).
        const char32_t codePoint = byte < 128 || !singleByte ? char32_t(byte) : singleByteCodePoint(m_encoding, uchar(byte));
        const bool defined = byte == 0 || codePoint != 0;
        const QString name = controlName(codePoint);
        const QString shown = !defined ? QString() : name.isEmpty() || codePoint == 32 ? fromCodePoint(codePoint) : QString();
        const QStringList cells{QString::number(byte), QStringLiteral("%1").arg(byte, 2, 16, QLatin1Char('0')).toUpper(), shown,
                                !defined ? tr("(undefined)") : name, defined && byte >= 32 ? htmlEntity(codePoint) : QString()};
        for (int column = 0; column < cells.size(); ++column) {
            auto *item = new QTableWidgetItem(cells[column]);
            if (defined)
                item->setData(kCodePointRole, quint32(codePoint));
            else
                item->setFlags(item->flags() & ~Qt::ItemIsEnabled);
            m_codePage->setItem(byte, column, item);
        }
    }
    m_codePage->resizeColumnsToContents();
}

void CharacterPanel::showBlock(int index)
{
    if (index < 0 || index >= int(std::size(kBlocks)))
        return;
    m_blocks->setCurrentIndex(index);
    showRange(kBlocks[index].first, kBlocks[index].last);
}

void CharacterPanel::showRange(char32_t first, char32_t last)
{
    m_gridFirst = first;
    const int count = int(last - first + 1);
    m_grid->clear();
    m_grid->setRowCount((count + kGridColumns - 1) / kGridColumns);
    for (int i = 0; i < count; ++i) {
        const char32_t codePoint = first + char32_t(i);
        auto *item = new QTableWidgetItem;
        item->setTextAlignment(Qt::AlignCenter);
        if (QChar::category(codePoint) == QChar::Other_NotAssigned || QChar::category(codePoint) == QChar::Other_Control) {
            item->setFlags(Qt::NoItemFlags);
        } else {
            item->setText(fromCodePoint(codePoint));
            item->setData(kCodePointRole, quint32(codePoint));
            item->setToolTip(describe(codePoint));
        }
        m_grid->setItem(i / kGridColumns, i % kGridColumns, item);
    }
}

bool CharacterPanel::find(const QString &text)
{
    const char32_t codePoint = parseCodePoint(text);
    if (codePoint == 0 || codePoint > 0x10FFFF)
        return false;
    int block = -1;
    for (int i = 0; i < int(std::size(kBlocks)); ++i) {
        if (codePoint >= kBlocks[i].first && codePoint <= kBlocks[i].last)
            block = i;
    }
    m_tabs->setCurrentIndex(1);
    if (block >= 0) {
        showBlock(block);
    } else { // not in a listed block: the 256 code points around it
        const char32_t first = codePoint & ~char32_t(0xFF);
        m_blocks->setCurrentIndex(-1);
        showRange(first, first + 0xFF);
    }
    const int index = int(codePoint - m_gridFirst);
    m_grid->setCurrentCell(index / kGridColumns, index % kGridColumns);
    m_info->setText(describe(codePoint));
    return true;
}

} // namespace wplus

#include "CalculatorPanel.h"

#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QFontDatabase>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <cstring>

namespace wplus {

// The bits of the result, 16 per row, the highest first; a click toggles one.
class BitGrid : public QWidget
{
    Q_OBJECT

public:
    explicit BitGrid(QWidget *parent = nullptr)
        : QWidget(parent)
    {
        setObjectName(QStringLiteral("calculatorBits"));
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        setToolTip(tr("Click a bit to toggle it"));
    }

    void setBits(quint64 bits, int width)
    {
        m_bits = bits;
        m_width = width;
        updateGeometry();
        update();
    }
    QSize sizeHint() const override { return {16 * cellHeight() + label() + 12, rows() * (cellHeight() + 2) + 2}; }
    QSize minimumSizeHint() const override { return {16 * minimumCell() + label() + 12, sizeHint().height()}; }

signals:
    void bitToggled(int bit);

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        painter.setFont(font());
        const QPalette pal = palette();
        for (int bit = m_width - 1; bit >= 0; --bit) {
            const QRect box = rectOf(bit);
            const bool on = (m_bits >> bit) & 1;
            painter.fillRect(box, on ? pal.color(QPalette::Highlight) : pal.color(QPalette::Base));
            painter.setPen(pal.color(QPalette::Mid));
            painter.drawRect(box.adjusted(0, 0, -1, -1));
            painter.setPen(on ? pal.color(QPalette::HighlightedText) : pal.color(QPalette::Text));
            painter.drawText(box, Qt::AlignCenter, on ? QStringLiteral("1") : QStringLiteral("0"));
            if (bit % 16 == 15 || bit == m_width - 1) { // the row's highest bit number on the left
                painter.setPen(pal.color(QPalette::PlaceholderText));
                painter.drawText(QRect(0, box.top(), label() - 4, box.height()), Qt::AlignRight | Qt::AlignVCenter,
                                 QString::number(bit));
            }
        }
    }
    void mousePressEvent(QMouseEvent *event) override
    {
        for (int bit = 0; bit < m_width; ++bit) {
            if (rectOf(bit).contains(event->position().toPoint())) {
                emit bitToggled(bit);
                return;
            }
        }
    }

private:
    int cellHeight() const { return fontMetrics().height() + 2; }
    int minimumCell() const { return fontMetrics().horizontalAdvance(QLatin1Char('0')) + 4; }
    // As wide as the dock allows, square at most.
    int cellWidth() const { return std::clamp((width() - label() - 10) / 16, minimumCell(), cellHeight()); }
    int label() const { return fontMetrics().horizontalAdvance(QStringLiteral("00")) + 6; }
    int rows() const { return std::max(1, m_width / 16); }
    QRect rectOf(int bit) const
    {
        const int fromTop = (m_width - 1 - bit);
        const int row = fromTop / 16;
        const int column = fromTop % 16;
        const int gap = column / 4 * 3; // a little room between nibbles
        return QRect(label() + column * cellWidth() + gap, 1 + row * (cellHeight() + 2), cellWidth(), cellHeight());
    }

    quint64 m_bits = 0;
    int m_width = 32;
};

namespace {

enum Row { HexRow, UnsignedRow, SignedRow, OctalRow, BinaryRow, CharRow, FloatRow, DoubleRow, RowCount };

} // namespace

CalculatorPanel::CalculatorPanel(QWidget *parent)
    : QWidget(parent)
    , m_input(new QLineEdit(this))
    , m_width(new QComboBox(this))
    , m_signed(new QCheckBox(tr("&Signed"), this))
    , m_results(new QTreeWidget(this))
    , m_bitGrid(new BitGrid(this))
    , m_message(new QLabel(this))
    , m_goTo(new QPushButton(tr("&Go to Offset"), this))
    , m_insert(new QPushButton(tr("&Insert"), this))
    , m_history(new QListWidget(this))
{
    setObjectName(QStringLiteral("calculatorPanel"));
    m_input->setObjectName(QStringLiteral("calculatorInput"));
    m_input->setPlaceholderText(tr("0x1F40 * 2, cur + 10h, sel >> 4, ReadUInt(0x3C), x = 5"));
    m_input->setClearButtonEnabled(true);
    m_input->setToolTip(tr("C expressions: + - * / % & | ^ ~ << >> ! && || ?:, casts like (uchar), 0x hex, 0b binary, "
                           "1F40h; the template functions read the document (ReadUInt(pos), FileSize(), ...).\n"
                           "Variables: ans (the last result), cur (the caret's offset), sel (the selected bytes' value), "
                           "selStart, selSize, size, and your own (x = ...).\nEnter keeps the result; Up/Down go through "
                           "the history."));
    m_input->installEventFilter(this);
    connect(m_input, &QLineEdit::textChanged, this, [this] { evaluate(false); });
    connect(m_input, &QLineEdit::returnPressed, this, [this] { evaluate(true); });

    m_width->setObjectName(QStringLiteral("calculatorWidth"));
    for (const int bits : {8, 16, 32, 64})
        m_width->addItem(tr("%1 bits").arg(bits), bits);
    m_width->setCurrentIndex(3);
    m_signed->setObjectName(QStringLiteral("calculatorSigned"));
    connect(m_width, &QComboBox::currentIndexChanged, this, [this] { display(m_result); });
    connect(m_signed, &QCheckBox::toggled, this, [this] { display(m_result); });

    m_results->setObjectName(QStringLiteral("calculatorResults"));
    m_results->setColumnCount(2);
    m_results->setHeaderHidden(true);
    m_results->setRootIsDecorated(false);
    m_results->setUniformRowHeights(true);
    m_results->setToolTip(tr("Double-click a row to copy it"));
    m_results->header()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    const QString labels[RowCount] = {tr("Hex"), tr("Unsigned"), tr("Signed"), tr("Octal"), tr("Binary"), tr("Characters"),
                                      tr("As float"), tr("As double")};
    QFont fixed = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    for (const QString &label : labels) {
        auto *item = new QTreeWidgetItem(m_results, {label, QString()});
        item->setFont(1, fixed);
    }
    m_results->setFixedHeight(m_results->sizeHintForRow(0) * RowCount + 2 * m_results->frameWidth() + 4);
    connect(m_results, &QTreeWidget::itemDoubleClicked, this,
            [this](QTreeWidgetItem *item) { copyRow(m_results->indexOfTopLevelItem(item)); });
    m_bitGrid->setFont(fixed);
    connect(m_bitGrid, &BitGrid::bitToggled, this, [this](int bit) {
        setInput(QStringLiteral("0x") + QString::number(bits() ^ (quint64(1) << bit), 16).toUpper());
    });

    m_message->setObjectName(QStringLiteral("calculatorMessage"));
    m_message->setWordWrap(true);
    m_goTo->setObjectName(QStringLiteral("calculatorGoTo"));
    m_goTo->setToolTip(tr("Selects the byte at the result in the document"));
    connect(m_goTo, &QPushButton::clicked, this, [this] { emit goToRequested(qint64(bits())); });
    m_insert->setObjectName(QStringLiteral("calculatorInsert"));
    m_insert->setToolTip(tr("Text editor: the result as typed (hex when the input has hex); hex view: its bytes "
                            "in the data inspector's byte order"));
    connect(m_insert, &QPushButton::clicked, this, [this] {
        const bool hex = m_input->text().contains(QLatin1String("0x"), Qt::CaseInsensitive);
        emit insertRequested(Calculator::plainText(m_result.value, hex), bits(), width());
    });

    m_history->setObjectName(QStringLiteral("calculatorHistory"));
    m_history->setToolTip(tr("Double-click to use an expression again"));
    connect(m_history, &QListWidget::itemDoubleClicked, this,
            [this](QListWidgetItem *item) { setInput(item->data(Qt::UserRole).toString()); });

    auto *options = new QHBoxLayout;
    options->addWidget(m_width);
    options->addWidget(m_signed);
    options->addStretch();
    auto *buttons = new QHBoxLayout;
    buttons->addWidget(m_goTo);
    buttons->addWidget(m_insert);
    buttons->addStretch();
    auto *layout = new QVBoxLayout(this);
    layout->addWidget(m_input);
    layout->addLayout(options);
    layout->addWidget(m_message);
    layout->addWidget(m_results);
    layout->addWidget(m_bitGrid);
    layout->addLayout(buttons);
    layout->addWidget(new QLabel(tr("History:"), this));
    layout->addWidget(m_history, 1);
    display({});
}

int CalculatorPanel::width() const
{
    return m_width->currentData().toInt();
}

bool CalculatorPanel::isSigned() const
{
    return m_signed->isChecked();
}

quint64 CalculatorPanel::bits() const
{
    return Calculator::truncated(m_result.value, width());
}

void CalculatorPanel::setWidth(int bits)
{
    const int index = m_width->findData(bits);
    if (index >= 0)
        m_width->setCurrentIndex(index);
}

void CalculatorPanel::setInput(const QString &text)
{
    m_input->setText(text);
    m_input->setFocus();
}

void CalculatorPanel::insertInput(const QString &text)
{
    m_input->insert(text);
    m_input->setFocus();
}

Calculator::Result CalculatorPanel::evaluateText(const QString &text) const
{
    Calculator::Context context = m_provider ? m_provider() : Calculator::Context();
    for (auto it = m_variables.begin(); it != m_variables.end(); ++it)
        context.variables.insert(it.key(), it.value());
    return Calculator::evaluate(text, context);
}

void CalculatorPanel::evaluate(bool remember)
{
    const QString text = m_input->text().trimmed();
    if (text.isEmpty()) {
        display({});
        return;
    }
    const Calculator::Result result = evaluateText(text);
    display(result);
    if (!remember || !result.error.isEmpty() || result.value.kind == TemplateValue::Kind::None)
        return;
    m_variables.insert(QStringLiteral("ans"), result.value);
    if (!result.assignedTo.isEmpty())
        m_variables.insert(result.assignedTo, result.value);
    auto *item = new QListWidgetItem(QStringLiteral("%1 = %2").arg(text, Calculator::plainText(result.value)));
    item->setData(Qt::UserRole, text);
    m_history->insertItem(0, item);
    while (m_history->count() > 200)
        delete m_history->takeItem(m_history->count() - 1);
    m_historyIndex = -1;
    m_input->selectAll(); // typing replaces it; "ans" continues
}

void CalculatorPanel::display(const Calculator::Result &result)
{
    m_result = result;
    const bool has = result.error.isEmpty() && (result.value.kind == TemplateValue::Kind::Int || result.value.kind == TemplateValue::Kind::Float);
    QString message = result.error;
    if (result.error.isEmpty() && result.value.kind == TemplateValue::Kind::Float)
        message = tr("= %1 (the rows show its integer part)").arg(Calculator::plainText(result.value));
    else if (result.error.isEmpty() && result.value.kind == TemplateValue::Kind::String)
        message = tr("= \"%1\"").arg(Calculator::plainText(result.value));
    if (!result.output.isEmpty())
        message += (message.isEmpty() ? QString() : QStringLiteral("\n")) + result.output.join(QLatin1Char('\n'));
    m_message->setText(message);
    m_message->setVisible(!message.isEmpty());
    const int w = width();
    const quint64 v = bits();
    const auto set = [this, has](int row, const QString &text) { m_results->topLevelItem(row)->setText(1, has ? text : QString()); };
    set(HexRow, QStringLiteral("0x") + Calculator::toText(v, 16, w));
    set(UnsignedRow, Calculator::toText(v, 10, w, false));
    set(SignedRow, Calculator::toText(v, 10, w, true));
    set(OctalRow, Calculator::toText(v, 8, w));
    set(BinaryRow, Calculator::toText(v, 2, w));
    set(CharRow, Calculator::characters(v, w));
    float f = 0;
    const quint32 low = quint32(v);
    std::memcpy(&f, &low, 4);
    double d = 0;
    std::memcpy(&d, &v, 8);
    set(FloatRow, w >= 32 ? QString::number(f, 'g', 9) : QString());
    set(DoubleRow, w >= 64 ? QString::number(d, 'g', 17) : QString());
    m_bitGrid->setBits(has ? v : 0, w);
    m_bitGrid->setEnabled(has);
    m_goTo->setEnabled(has);
    m_insert->setEnabled(has);
}

void CalculatorPanel::copyRow(int row)
{
    if (row < 0 || row >= RowCount)
        return;
    const QString text = m_results->topLevelItem(row)->text(1);
    if (!text.isEmpty())
        QApplication::clipboard()->setText(text);
}

bool CalculatorPanel::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == m_input && event->type() == QEvent::KeyPress) {
        const int key = static_cast<QKeyEvent *>(event)->key();
        if ((key == Qt::Key_Up || key == Qt::Key_Down) && m_history->count() > 0) {
            m_historyIndex = std::clamp(m_historyIndex + (key == Qt::Key_Up ? 1 : -1), -1, m_history->count() - 1);
            m_input->setText(m_historyIndex < 0 ? QString() : m_history->item(m_historyIndex)->data(Qt::UserRole).toString());
            return true;
        }
    }
    return QWidget::eventFilter(watched, event);
}

} // namespace wplus

#include "CalculatorPanel.moc"

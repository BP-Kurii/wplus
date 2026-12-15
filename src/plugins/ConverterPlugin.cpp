#include "ConverterPlugin.h"

#include "TextTools.h"

#include <wplus/ColorLiteral.h>

#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QPointer>
#include <QDateTime>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFontDatabase>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSpinBox>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <atomic>
#include <cctype>
#include <thread>

namespace wplus {

namespace {

constexpr qint64 kMaxDocument = 64 * 1024 * 1024; // what a tool works on at most
constexpr qint64 kAround = 512;                   // how far the word at the caret may reach

// The characters of the word at the caret, per target.
bool belongs(ConverterPlugin::Target target, char c)
{
    const auto u = static_cast<unsigned char>(c);
    const bool alnum = std::isalnum(u) || u >= 0x80;
    switch (target) {
    case ConverterPlugin::Target::Word: return alnum || c == '_' || c == '-';
    case ConverterPlugin::Target::Number: return std::isalnum(u) || c == '-';
    case ConverterPlugin::Target::Time: return std::isalnum(u) || c == '-' || c == ':' || c == '.' || c == '+';
    case ConverterPlugin::Target::Token: return std::isalnum(u) || c == '-' || c == '_' || c == '.' || c == '=';
    case ConverterPlugin::Target::Document: break;
    }
    return false;
}

QString tr(const char *text)
{
    return ConverterPlugin::tr(text);
}

} // namespace

QString ConverterPlugin::name() const
{
    return tr("Text Tools");
}

QString ConverterPlugin::description() const
{
    return tr("Encodes and decodes text (Base64, URL, HTML, Quoted-Printable, JSON and C strings, hex), decodes XOR, ROT and "
              "Base64 with own alphabets, shows JWTs, "
              "generates UUIDs, random text, Lorem ipsum and dates, and converts Unix times, numbers and case styles.");
}

void ConverterPlugin::initialize(PluginHost &host)
{
    m_host = &host;
    using namespace TextTools;
    const QStringList code{tr("Encode/Decode")};
    const auto bytes = [](QByteArray (*f)(const QByteArray &)) {
        return [f](const QByteArray &in) -> std::optional<QByteArray> { return f(in); };
    };
    const auto text = [this](auto f) {
        return [this, f](const QByteArray &in) -> std::optional<QByteArray> {
            EditorAccess *editor = m_host->activeEditor();
            const auto out = f(editor->decodeText(in));
            if (!out)
                return std::nullopt;
            return editor->encodeText(*out);
        };
    };
    const auto always = [](QString (*f)(const QString &)) { return [f](const QString &in) { return std::optional<QString>(f(in)); }; };
    const QString notBase64 = tr("The text is not Base64.");
    addEncoder(tr("Base64 Encode"), QStringLiteral("base64Encode"), bytes(base64Encode), {});
    addEncoder(tr("Base64 Decode"), QStringLiteral("base64Decode"), base64Decode, notBase64);
    addEncoder(tr("URL Encode"), QStringLiteral("urlEncode"), bytes(urlEncode), {});
    addEncoder(tr("URL Decode"), QStringLiteral("urlDecode"), urlDecode, tr("The text has a % that is not followed by two hex digits."));
    addEncoder(tr("HTML Entities Encode"), QStringLiteral("htmlEncode"), text(always(htmlEncode)), {});
    addEncoder(tr("HTML Entities Decode"), QStringLiteral("htmlDecode"), text(always(htmlDecode)), {});
    addEncoder(tr("Quoted-Printable Encode"), QStringLiteral("qpEncode"), bytes(quotedPrintableEncode), {});
    addEncoder(tr("Quoted-Printable Decode"), QStringLiteral("qpDecode"), quotedPrintableDecode,
               tr("The text has a = that is not followed by two hex digits."));
    addEncoder(tr("JSON String Escape"), QStringLiteral("jsonEscape"), text(always(jsonEscape)), {});
    addEncoder(tr("JSON String Unescape"), QStringLiteral("jsonUnescape"), text(jsonUnescape),
               tr("The text has a backslash that is no JSON escape."));
    addEncoder(tr("C String Escape"), QStringLiteral("cEscape"), bytes(cEscape), {});
    addEncoder(tr("C String Unescape"), QStringLiteral("cUnescape"), cUnescape, tr("The text has a backslash that is no C escape."));
    addEncoder(tr("Escape as \\uXXXX"), QStringLiteral("unicodeEscape"), text(always(unicodeEscape)), {});
    addEncoder(tr("Unescape \\uXXXX"), QStringLiteral("unicodeUnescape"), text(always(unicodeUnescape)), {});
    // The first commands of the plugin (shortcut ids kept).
    addEncoder(tr("Text to Hex"), QStringLiteral("asciiToHex"), bytes(toHex), {});
    addEncoder(tr("Hex to Text"), QStringLiteral("hexToAscii"), fromHex,
               tr("The text is not hexadecimal: only 0-9, A-F and spaces are allowed, and the number of digits must be even."));

    connect(host.addToolAction(code, tr("XOR, ROT, Base64 Alphabet..."), QStringLiteral("decodeBytes")), &QAction::triggered, this,
            &ConverterPlugin::decodeBytes);
    connect(host.addToolAction({}, tr("Show JWT..."), QStringLiteral("showJwt")), &QAction::triggered, this, &ConverterPlugin::showJwt);
    connect(host.addToolAction({}, tr("Pick Color..."), QStringLiteral("pickColor")), &QAction::triggered, this, [this] { pickColor(); });
    connect(host.addToolAction({}, tr("Text Statistics..."), QStringLiteral("textStatistics")), &QAction::triggered, this,
            &ConverterPlugin::textStatistics);
    host.addContextMenuProvider(this);

    const QStringList generate{tr("Generate")};
    connect(host.addToolAction(generate, tr("UUID"), QStringLiteral("uuid")), &QAction::triggered, this,
            [this] { insert(TextTools::uuid(false, false)); });
    connect(host.addToolAction(generate, tr("GUID {UPPER CASE}"), QStringLiteral("guid")), &QAction::triggered, this,
            [this] { insert(TextTools::uuid(true, true)); });
    connect(host.addToolAction(generate, tr("Random Text..."), QStringLiteral("randomText")), &QAction::triggered, this,
            &ConverterPlugin::randomText);
    connect(host.addToolAction(generate, tr("Lorem Ipsum (One Paragraph)"), QStringLiteral("lorem1")), &QAction::triggered, this,
            [this] {
                if (EditorAccess *editor = m_host->activeEditor())
                    insert(TextTools::loremIpsum(1, QString::fromLatin1(editor->lineEnding())));
            });
    connect(host.addToolAction(generate, tr("Lorem Ipsum (Five Paragraphs)"), QStringLiteral("lorem5")), &QAction::triggered, this,
            [this] {
                if (EditorAccess *editor = m_host->activeEditor())
                    insert(TextTools::loremIpsum(5, QString::fromLatin1(editor->lineEnding())));
            });
    connect(host.addToolAction(generate, tr("Date and Time..."), QStringLiteral("dateTimeAsk")), &QAction::triggered, this,
            [this] { dateTime(true); });
    connect(host.addToolAction(generate, tr("Insert Date and Time"), QStringLiteral("dateTime")), &QAction::triggered, this,
            [this] { dateTime(false); });

    const QStringList convert{tr("Convert")};
    connect(host.addToolAction(convert, tr("Unix Time ↔ Date"), QStringLiteral("unixTime")), &QAction::triggered, this, [this] {
        apply(Target::Time, [this](const QByteArray &in) -> std::optional<QByteArray> {
            EditorAccess *editor = m_host->activeEditor();
            const auto out = TextTools::convertUnixTime(editor->decodeText(in));
            return out ? std::optional<QByteArray>(editor->encodeText(*out)) : std::nullopt;
        }, tr("This is neither a Unix time (seconds or milliseconds) nor a date such as 2026-11-18T10:00:00Z."));
    });
    const struct
    {
        TextTools::NumberBase base;
        const char *text;
        const char *id;
    } bases[] = {{TextTools::NumberBase::Decimal, QT_TR_NOOP("To Decimal"), "toDecimal"},
                 {TextTools::NumberBase::Hex, QT_TR_NOOP("To Hexadecimal"), "toHexadecimal"},
                 {TextTools::NumberBase::Binary, QT_TR_NOOP("To Binary"), "toBinary"},
                 {TextTools::NumberBase::Octal, QT_TR_NOOP("To Octal"), "toOctal"}};
    for (const auto &entry : bases) {
        connect(host.addToolAction(convert, tr(entry.text), QLatin1String(entry.id)), &QAction::triggered, this,
                [this, base = entry.base] {
                    apply(Target::Number, [this, base](const QByteArray &in) -> std::optional<QByteArray> {
                        EditorAccess *editor = m_host->activeEditor();
                        const auto out = TextTools::convertNumbers(editor->decodeText(in), base);
                        return out ? std::optional<QByteArray>(editor->encodeText(*out)) : std::nullopt;
                    }, tr("No number found, or a number is too large (at most 64 bits)."));
                });
    }
    const struct
    {
        TextTools::CaseStyle style;
        const char *text;
        const char *id;
    } styles[] = {{TextTools::CaseStyle::Camel, "camelCase", "camelCase"},
                  {TextTools::CaseStyle::Pascal, "PascalCase", "pascalCase"},
                  {TextTools::CaseStyle::Snake, "snake_case", "snakeCase"},
                  {TextTools::CaseStyle::Kebab, "kebab-case", "kebabCase"},
                  {TextTools::CaseStyle::Constant, "UPPER_CASE", "constantCase"}};
    for (const auto &entry : styles) {
        connect(host.addToolAction(convert, QString::fromLatin1(entry.text).replace(QLatin1Char('&'), QLatin1String("&&")),
                                   QLatin1String(entry.id)),
                &QAction::triggered, this, [this, style = entry.style] {
                    apply(Target::Word, [this, style](const QByteArray &in) -> std::optional<QByteArray> {
                        EditorAccess *editor = m_host->activeEditor();
                        return editor->encodeText(TextTools::convertCase(editor->decodeText(in), style));
                    }, {});
                });
    }
}

void ConverterPlugin::shutdown()
{
    if (m_host)
        m_host->removeContextMenuProvider(this);
}

// ---------------------------------------------------------------- colors

namespace {

struct FoundColor
{
    qint64 offset = 0; // of the line part read
    ColorLiteral literal;
};

// The color value at `offset`, from the text around it.
std::optional<FoundColor> colorAt(EditorAccess *editor, qint64 offset)
{
    const qint64 from = std::max<qint64>(0, offset - 200);
    const QByteArray around = editor->textReader()(from, std::min(editor->size(), offset + 200) - from);
    // Only the line of the offset.
    const qint64 local = offset - from;
    const qsizetype lineStart = around.lastIndexOf('\n', std::max<qint64>(0, local - 1)) + 1;
    qsizetype lineEnd = around.indexOf('\n', local);
    if (lineEnd < 0)
        lineEnd = around.size();
    const QByteArrayView line = QByteArrayView(around).sliced(lineStart, lineEnd - lineStart);
    if (const auto literal = colorLiteralAt(line, local - lineStart, true))
        return FoundColor{from + lineStart, *literal};
    return std::nullopt;
}

} // namespace

void ConverterPlugin::entries(const ContextMenuRequest &request, std::vector<ContextMenuEntry> &entries)
{
    EditorAccess *editor = m_host->activeEditor();
    if (editor && colorAt(editor, request.offset))
        entries.push_back({QStringLiteral("editColor"), tr("Edit Color..."), {}, true, false, false});
}

void ConverterPlugin::run(const ContextMenuRequest &request, const QString &id)
{
    EditorAccess *editor = m_host->activeEditor();
    if (id == QLatin1String("editColor") && editor) {
        editor->setSelection(request.offset, request.offset);
        pickColor();
    }
}

bool ConverterPlugin::pickColor(const std::optional<QColor> &chosen)
{
    EditorAccess *editor = m_host->activeEditor();
    if (!editor)
        return false;
    const qint64 at = editor->hasSelection() ? editor->selectionStart() : editor->caretPosition();
    if (const auto found = colorAt(editor, at)) {
        const auto color = chosen ? chosen : m_host->pickColor(found->literal.color, tr("Edit Color"), true);
        if (!color)
            return false;
        const QByteArray text = formatColorLiteral(found->literal, *color);
        const qint64 start = found->offset + found->literal.start;
        editor->setSelection(start, start + found->literal.length);
        if (!editor->replaceSelection(editor->encodeText(QString::fromLatin1(text)))) {
            message(tr("The document is read-only."));
            return false;
        }
        return true;
    }
    const QColor last = QColor::fromString(m_host->value(QStringLiteral("color/last"), QStringLiteral("#3874D8")).toString());
    const auto color = chosen ? chosen : m_host->pickColor(last, tr("Insert Color"), true);
    if (!color)
        return false;
    m_host->setValue(QStringLiteral("color/last"), color->name(QColor::HexArgb));
    const QByteArray notation = m_host->value(QStringLiteral("color/format"), QStringLiteral("hex")).toString().toLatin1();
    return insert(QString::fromLatin1(formatColor(*color, notation)));
}

// Preferences > Plugins > Text Tools: how a new color is written.
namespace {

class TextToolsPage : public QWidget, public PluginSettingsPage
{
public:
    TextToolsPage(PluginHost *host, QWidget *parent)
        : QWidget(parent)
        , m_host(host)
        , m_format(new QComboBox(this))
    {
        m_format->setObjectName(QStringLiteral("colorFormat"));
        m_format->addItem(QStringLiteral("#ff8800"), QStringLiteral("hex"));
        m_format->addItem(QStringLiteral("#FF8800"), QStringLiteral("HEX"));
        m_format->addItem(QStringLiteral("rgb(255, 136, 0)"), QStringLiteral("rgb"));
        m_format->addItem(QStringLiteral("hsl(32, 100%, 50%)"), QStringLiteral("hsl"));
        m_format->setCurrentIndex(std::max(0, m_format->findData(host->value(QStringLiteral("color/format"), QStringLiteral("hex")))));
        auto *layout = new QFormLayout(this);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->addRow(ConverterPlugin::tr("New colors as:"), m_format);
        layout->addRow(new QLabel(ConverterPlugin::tr("Pick Color writes a changed color in the notation it had; a new "
                                                      "one in this notation. The picker itself is set up in "
                                                      "Preferences > Appearance > Colors."),
                                  this));
    }
    QWidget *widget() override { return this; }
    void apply() override { m_host->setValue(QStringLiteral("color/format"), m_format->currentData()); }

private:
    PluginHost *m_host;
    QComboBox *m_format;
};

} // namespace

PluginSettingsPage *ConverterPlugin::createSettingsPage(QWidget *parent)
{
    return new TextToolsPage(m_host, parent);
}

// ---------------------------------------------------------------- text statistics

void ConverterPlugin::textStatistics()
{
    EditorAccess *editor = m_host->activeEditor();
    if (!editor)
        return;
    const bool selection = editor->hasSelection();
    const qint64 start = selection ? editor->selectionStart() : 0;
    const qint64 length = (selection ? editor->selectionEnd() : editor->size()) - start;
    const auto reader = editor->textReader();
    constexpr qint64 kAtOnce = 16 * 1024 * 1024;

    QDialog dialog(m_host->window());
    dialog.setObjectName(QStringLiteral("textStatisticsDialog"));
    dialog.setWindowTitle(selection ? tr("Text Statistics: Selection") : tr("Text Statistics: %1").arg(editor->displayName()));
    auto *form = new QFormLayout(&dialog);
    const char *names[] = {QT_TR_NOOP("Characters:"), QT_TR_NOOP("Characters without blanks:"), QT_TR_NOOP("Words:"),
                           QT_TR_NOOP("Sentences:"), QT_TR_NOOP("Lines:"), QT_TR_NOOP("Paragraphs:"), QT_TR_NOOP("Bytes:"),
                           QT_TR_NOOP("Reading time:")};
    QLabel *values[8];
    for (int i = 0; i < 8; ++i) {
        values[i] = new QLabel(tr("counting…"), &dialog);
        values[i]->setObjectName(QStringLiteral("statistic%1").arg(i));
        values[i]->setTextInteractionFlags(Qt::TextSelectableByMouse);
        values[i]->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        form->addRow(tr(names[i]), values[i]);
    }
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close, &dialog);
    QPushButton *copy = buttons->addButton(tr("Copy"), QDialogButtonBox::ActionRole);
    copy->setEnabled(false);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    form->addRow(buttons);

    const auto show = [values, copy, &dialog](const TextTools::TextStatistics &s) {
        const QLocale locale;
        const qint64 numbers[] = {s.characters, s.nonBlank, s.words, s.sentences, s.lines, s.paragraphs, s.bytes};
        for (int i = 0; i < 7; ++i)
            values[i]->setText(locale.toString(numbers[i]));
        values[7]->setText(s.words == 0 ? QStringLiteral("–") : tr("about %n minute(s)", nullptr, s.readingMinutes()));
        copy->setEnabled(true);
        QObject::connect(copy, &QPushButton::clicked, &dialog, [values] {
            QStringList lines;
            for (QLabel *value : values)
                if (auto *form = qobject_cast<QFormLayout *>(value->parentWidget()->layout()))
                    if (auto *label = qobject_cast<QLabel *>(form->labelForField(value)))
                        lines << label->text() + QLatin1Char(' ') + value->text();
            QApplication::clipboard()->setText(lines.join(QLatin1Char('\n')));
        });
    };

    std::atomic_bool cancel = false;
    std::thread worker;
    if (length <= kAtOnce) {
        show(TextTools::countText(editor->decodeText(reader(start, length)), length));
    } else {
        // Large: on a worker thread, piece by piece (cut at line breaks); decoded as UTF-8.
        QPointer<QDialog> guard(&dialog);
        worker = std::thread([reader, start, length, &cancel, guard, show] {
            TextTools::TextStatistics s;
            s.bytes = length;
            QByteArray carry;
            for (qint64 at = start; at < start + length && !cancel; at += 4 * 1024 * 1024) {
                QByteArray piece = carry + reader(at, std::min<qint64>(4 * 1024 * 1024, start + length - at));
                const qsizetype cut = at + 4 * 1024 * 1024 >= start + length ? piece.size() : piece.lastIndexOf('\n') + 1;
                carry = piece.mid(cut > 0 ? cut : piece.size());
                s.add(QString::fromUtf8(piece.first(cut > 0 ? cut : piece.size())));
            }
            s.add(QString::fromUtf8(carry));
            s.finish();
            if (!cancel)
                QMetaObject::invokeMethod(guard.data(), [show, s] { show(s); }, Qt::QueuedConnection);
        });
    }
    dialog.exec();
    cancel = true;
    if (worker.joinable())
        worker.join();
}

void ConverterPlugin::addEncoder(const QString &text, const QString &id,
                                 const std::function<std::optional<QByteArray>(const QByteArray &)> &change, const QString &failure,
                                 Target target)
{
    QAction *action = m_host->addToolAction({tr("Encode/Decode")}, text, id);
    connect(action, &QAction::triggered, this, [this, change, failure, target] { apply(target, change, failure); });
}

void ConverterPlugin::message(const QString &text)
{
    QMessageBox::information(m_host->window(), name(), text);
}

bool ConverterPlugin::apply(Target target, const std::function<std::optional<QByteArray>(const QByteArray &)> &change,
                            const QString &failure)
{
    EditorAccess *editor = m_host->activeEditor();
    if (!editor)
        return false;
    if (!editor->hasSelection()) {
        if (target == Target::Document) {
            if (editor->size() > kMaxDocument) {
                message(tr("The document is too large for this tool: select a part of it."));
                return false;
            }
            editor->setSelection(0, editor->size());
        } else {
            // The word at the caret.
            const qint64 caret = editor->caretPosition();
            const qint64 from = std::max<qint64>(0, caret - kAround);
            const QByteArray around = editor->textReader()(from, std::min(editor->size(), caret + kAround) - from);
            qint64 start = caret - from;
            qint64 end = start;
            while (start > 0 && belongs(target, around[start - 1]))
                --start;
            while (end < around.size() && belongs(target, around[end]))
                ++end;
            if (start == end) {
                message(tr("Select the text first, or put the cursor into a word."));
                return false;
            }
            editor->setSelection(from + start, from + end);
        }
    }
    const QByteArray input = editor->selectedBytes();
    if (input.isEmpty() && editor->hasSelection()) {
        message(tr("The selection is too large for this tool."));
        return false;
    }
    const std::optional<QByteArray> output = change(input);
    if (!output) {
        message(failure);
        return false;
    }
    if (*output == input)
        return true;
    if (!editor->replaceSelection(*output))
        openResult(editor, *output);
    return true;
}

void ConverterPlugin::openResult(EditorAccess *editor, const QByteArray &output)
{
    // A read-only document (a downloaded page, a large file, the reading view) keeps its text:
    // the result opens in a new tab instead.
    m_host->openText(tr("Result from %1").arg(editor->displayName()), editor->decodeText(output).toUtf8(), QString());
    m_host->showStatusMessage(tr("The document is read-only: the result is in a new tab."), 5000);
}

bool ConverterPlugin::insert(const QString &text)
{
    EditorAccess *editor = m_host->activeEditor();
    if (!editor || text.isEmpty())
        return false;
    if (!editor->replaceSelection(editor->encodeText(text))) {
        message(tr("The document is read-only."));
        return false;
    }
    const qint64 end = editor->selectionEnd(); // the caret after the inserted text
    editor->setSelection(end, end);
    return true;
}

QByteArray ConverterPlugin::toHex(const QByteArray &bytes)
{
    return bytes.toHex().toUpper();
}

std::optional<QByteArray> ConverterPlugin::fromHex(const QByteArray &hex)
{
    QByteArray digits;
    for (const char c : hex) {
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n')
            continue;
        if (!std::isxdigit(static_cast<unsigned char>(c)))
            return std::nullopt;
        digits.append(c);
    }
    if (digits.size() % 2 != 0)
        return std::nullopt;
    return QByteArray::fromHex(digits);
}

// ---------------------------------------------------------------- JWT

void ConverterPlugin::showJwt()
{
    EditorAccess *editor = m_host->activeEditor();
    if (!editor)
        return;
    QByteArray token;
    if (editor->hasSelection()) {
        token = editor->selectedBytes();
    } else {
        const qint64 caret = editor->caretPosition();
        const qint64 from = std::max<qint64>(0, caret - 8192);
        const QByteArray around = editor->textReader()(from, std::min(editor->size(), caret + 8192) - from);
        qint64 start = caret - from;
        qint64 end = start;
        while (start > 0 && belongs(Target::Token, around[start - 1]))
            --start;
        while (end < around.size() && belongs(Target::Token, around[end]))
            ++end;
        token = around.mid(start, end - start);
    }
    if (token.startsWith("Bearer "))
        token = token.mid(7);
    const auto jwt = TextTools::decodeJwt(token);
    if (!jwt) {
        message(tr("Select a JSON Web Token (three parts of Base64 separated by dots, e.g. eyJhbGciOi...), or put the cursor into one."));
        return;
    }
    QDialog dialog(m_host->window());
    dialog.setObjectName(QStringLiteral("jwtDialog"));
    dialog.setWindowTitle(tr("JSON Web Token"));
    dialog.resize(640, 560);
    auto *layout = new QVBoxLayout(&dialog);
    const QFont mono = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    const auto section = [&](const QString &title, const QString &text, const char *name) {
        layout->addWidget(new QLabel(QStringLiteral("<b>%1</b>").arg(title.toHtmlEscaped()), &dialog));
        auto *view = new QPlainTextEdit(text, &dialog);
        view->setObjectName(QLatin1String(name));
        view->setReadOnly(true);
        view->setFont(mono);
        layout->addWidget(view, name == QByteArrayView("jwtPayload") ? 3 : 1);
    };
    section(tr("Header"), QString::fromUtf8(jwt->header), "jwtHeader");
    section(tr("Payload"), QString::fromUtf8(jwt->payload), "jwtPayload");
    QStringList facts;
    const QDateTime now = QDateTime::currentDateTimeUtc();
    const QLocale locale;
    for (const TextTools::Jwt::Time &time : jwt->times) {
        QString line = QStringLiteral("%1: %2").arg(time.claim, locale.toString(time.when.toLocalTime(), QLocale::LongFormat));
        if (time.claim == QLatin1String("exp"))
            line += QLatin1Char(' ') + (time.when < now ? tr("(expired)") : tr("(still valid)"));
        if (time.claim == QLatin1String("nbf") && time.when > now)
            line += QLatin1Char(' ') + tr("(not valid yet)");
        facts << line;
    }
    facts << (jwt->signedToken ? tr("Signature (%1): not checked").arg(jwt->algorithm.isEmpty() ? tr("unknown") : jwt->algorithm)
                               : tr("Not signed"));
    auto *info = new QLabel(facts.join(QLatin1Char('\n')), &dialog);
    info->setObjectName(QStringLiteral("jwtInfo"));
    info->setTextInteractionFlags(Qt::TextSelectableByMouse);
    layout->addWidget(info);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close, &dialog);
    QPushButton *copy = buttons->addButton(tr("Copy Payload"), QDialogButtonBox::ActionRole);
    QPushButton *open = buttons->addButton(tr("Open as JSON"), QDialogButtonBox::ActionRole);
    connect(copy, &QPushButton::clicked, &dialog, [jwt] { QApplication::clipboard()->setText(QString::fromUtf8(jwt->payload)); });
    connect(open, &QPushButton::clicked, &dialog, [this, jwt, &dialog] {
        m_host->openText(QStringLiteral("token.json"),
                         "{\n  \"header\": " + jwt->header.trimmed().replace("\n", "\n  ") + ",\n  \"payload\": "
                             + (jwt->payload.trimmed().startsWith('{') ? jwt->payload.trimmed().replace("\n", "\n  ")
                                                                       : QByteArray("\"") + jwt->payload + "\"")
                             + "\n}\n",
                         QStringLiteral("json"));
        dialog.accept();
    });
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    layout->addWidget(buttons);
    dialog.exec();
}

// ---------------------------------------------------------------- XOR, ROT, Base64 alphabet

namespace {

enum DecodeMethod { Xor, Rot, Rot47, Base64Decode, Base64Encode };

// Bytes as a preview: printable ASCII, line breaks and tabs; everything else as a dot.
QString printable(QByteArrayView bytes, qsizetype limit)
{
    QString out;
    const qsizetype n = std::min(bytes.size(), limit);
    out.reserve(n);
    for (qsizetype i = 0; i < n; ++i) {
        const auto c = quint8(bytes[i]);
        out += (c >= 0x20 && c < 0x7F) || c == '\n' || c == '\t' ? QChar(c) : QChar(0x00B7);
    }
    return out;
}

// "41", "DE AD BE EF", "0x41 0x42" or, as text, the key's bytes.
std::optional<QByteArray> keyBytes(const QString &text, bool asText)
{
    if (asText)
        return text.toUtf8();
    QString hex = text;
    hex.remove(QStringLiteral("0x"), Qt::CaseInsensitive);
    hex.remove(QLatin1Char(','));
    return ConverterPlugin::fromHex(hex.toLatin1());
}

} // namespace

void ConverterPlugin::decodeBytes()
{
    EditorAccess *editor = m_host->activeEditor();
    if (!editor)
        return;
    if (!editor->hasSelection() && editor->size() > kMaxDocument) {
        message(tr("The document is too large for this tool: select a part of it."));
        return;
    }
    const QByteArray input = editor->hasSelection() ? editor->selectedBytes() : editor->textReader()(0, editor->size());
    const QByteArray sample = input.left(1024 * 1024); // what the preview shows

    QDialog dialog(m_host->window());
    dialog.setObjectName(QStringLiteral("decodeDialog"));
    dialog.setWindowTitle(editor->hasSelection() ? tr("Decode Bytes: Selection") : tr("Decode Bytes: %1").arg(editor->displayName()));
    dialog.resize(720, 560);
    auto *form = new QFormLayout(&dialog);
    auto *method = new QComboBox(&dialog);
    method->setObjectName(QStringLiteral("decodeMethod"));
    method->addItem(tr("XOR with a key"), Xor);
    method->addItem(tr("ROT (shift letters)"), Rot);
    method->addItem(QStringLiteral("ROT47"), Rot47);
    method->addItem(tr("Base64 decode with an own alphabet"), Base64Decode);
    method->addItem(tr("Base64 encode with an own alphabet"), Base64Encode);
    method->setCurrentIndex(std::max(0, method->findData(m_host->value(QStringLiteral("decode/method"), int(Xor)))));
    form->addRow(tr("Method:"), method);

    auto *keyRow = new QWidget(&dialog);
    auto *keyLayout = new QHBoxLayout(keyRow);
    keyLayout->setContentsMargins(0, 0, 0, 0);
    auto *key = new QLineEdit(m_host->value(QStringLiteral("decode/key"), QStringLiteral("2A")).toString(), keyRow);
    key->setObjectName(QStringLiteral("decodeKey"));
    key->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    key->setToolTip(tr("Hex bytes, e.g. 2A or DE AD BE EF; the key is repeated over the data."));
    auto *keyAsText = new QCheckBox(tr("Key as text"), keyRow);
    keyAsText->setObjectName(QStringLiteral("decodeKeyAsText"));
    keyAsText->setChecked(m_host->value(QStringLiteral("decode/keyAsText"), false).toBool());
    keyLayout->addWidget(key, 1);
    keyLayout->addWidget(keyAsText);
    form->addRow(tr("Key:"), keyRow);
    auto *shift = new QSpinBox(&dialog);
    shift->setObjectName(QStringLiteral("decodeShift"));
    shift->setRange(1, 25);
    shift->setValue(m_host->value(QStringLiteral("decode/shift"), 13).toInt());
    form->addRow(tr("Shift:"), shift);
    auto *alphabet = new QLineEdit(m_host->value(QStringLiteral("decode/alphabet"), QString::fromLatin1(TextTools::standardBase64Alphabet())).toString(),
                                   &dialog);
    alphabet->setObjectName(QStringLiteral("decodeAlphabet"));
    alphabet->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    alphabet->setToolTip(tr("64 different characters in the order of their values, and optionally the padding character."));
    form->addRow(tr("Alphabet:"), alphabet);

    // Trying every key (XOR: each single byte; ROT: each shift), best-looking text first.
    auto *tryRow = new QWidget(&dialog);
    auto *tryLayout = new QHBoxLayout(tryRow);
    tryLayout->setContentsMargins(0, 0, 0, 0);
    auto *known = new QLineEdit(tryRow);
    known->setObjectName(QStringLiteral("decodeKnown"));
    known->setPlaceholderText(tr("Text the result must contain (optional), e.g. http or MZ"));
    auto *tryAll = new QPushButton(tr("Try All Keys"), tryRow);
    tryAll->setObjectName(QStringLiteral("decodeTryAll"));
    tryLayout->addWidget(known, 1);
    tryLayout->addWidget(tryAll);
    form->addRow(tr("Contains:"), tryRow);
    auto *guesses = new QTreeWidget(&dialog);
    guesses->setObjectName(QStringLiteral("decodeGuesses"));
    guesses->setHeaderLabels({tr("Key"), tr("Text"), tr("Result")});
    guesses->setRootIsDecorated(false);
    guesses->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    guesses->hide();
    form->addRow(guesses);

    auto *preview = new QPlainTextEdit(&dialog);
    preview->setObjectName(QStringLiteral("decodePreview"));
    preview->setReadOnly(true);
    preview->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    preview->setLineWrapMode(QPlainTextEdit::NoWrap);
    form->addRow(tr("Result:"), preview);
    auto *status = new QLabel(&dialog);
    status->setObjectName(QStringLiteral("decodeStatus"));
    form->addRow(status);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close, &dialog);
    QPushButton *replace = buttons->addButton(tr("Replace"), QDialogButtonBox::AcceptRole);
    replace->setObjectName(QStringLiteral("decodeReplace"));
    QPushButton *open = buttons->addButton(tr("Open in New Tab"), QDialogButtonBox::ActionRole);
    open->setObjectName(QStringLiteral("decodeOpen"));
    form->addRow(buttons);

    // The change of the current settings, or nullopt (with the reason in `why`).
    const auto change = [=](const QByteArray &in, QString *why) -> std::optional<QByteArray> {
        switch (method->currentData().toInt()) {
        case Xor: {
            const auto k = keyBytes(key->text(), keyAsText->isChecked());
            if (!k || k->isEmpty()) {
                *why = tr("Enter the key as hex bytes, e.g. 2A or DE AD, or check \"Key as text\".");
                return std::nullopt;
            }
            return TextTools::xorBytes(in, *k);
        }
        case Rot: return TextTools::rotate(in, shift->value());
        case Rot47: return TextTools::rot47(in);
        case Base64Decode:
        case Base64Encode: {
            const QByteArray letters = alphabet->text().toLatin1();
            if (!TextTools::isBase64Alphabet(letters)) {
                *why = tr("The alphabet needs 64 different characters (and optionally a 65th for padding).");
                return std::nullopt;
            }
            if (method->currentData().toInt() == Base64Encode)
                return TextTools::base64EncodeWith(in, letters);
            const auto out = TextTools::base64DecodeWith(in, letters);
            if (!out)
                *why = tr("The text has characters that are not in the alphabet.");
            return out;
        }
        }
        return std::nullopt;
    };
    const auto update = [=] {
        const int m = method->currentData().toInt();
        for (QWidget *w : {static_cast<QWidget *>(keyRow), static_cast<QWidget *>(shift), static_cast<QWidget *>(alphabet)}) {
            w->setVisible((w == keyRow && m == Xor) || (w == shift && m == Rot)
                          || (w == alphabet && (m == Base64Decode || m == Base64Encode)));
            if (QWidget *label = form->labelForField(w))
                label->setVisible(w->isVisible());
        }
        tryRow->setVisible(m == Xor || m == Rot);
        form->labelForField(tryRow)->setVisible(tryRow->isVisible());
        if (!tryRow->isVisible())
            guesses->hide();
        // A base64 preview of a cut sample ends at a whole group.
        QByteArray part = sample;
        if (m == Base64Decode && sample.size() < input.size()) {
            part.truncate(part.size() / 4 * 4);
        }
        QString why;
        const auto out = change(part, &why);
        preview->setPlainText(out ? printable(*out, 64 * 1024) : QString());
        status->setText(out ? (sample.size() < input.size() ? tr("The preview shows the start.") : QString()) : why);
        replace->setEnabled(out.has_value());
        open->setEnabled(out.has_value());
    };
    connect(method, &QComboBox::currentIndexChanged, &dialog, update);
    connect(key, &QLineEdit::textChanged, &dialog, update);
    connect(keyAsText, &QCheckBox::toggled, &dialog, update);
    connect(shift, &QSpinBox::valueChanged, &dialog, update);
    connect(alphabet, &QLineEdit::textChanged, &dialog, update);
    connect(tryAll, &QPushButton::clicked, &dialog, [=] {
        const bool xorMethod = method->currentData().toInt() == Xor;
        const QByteArray wanted = known->text().toUtf8();
        const auto found = xorMethod ? TextTools::guessXorKeys(sample, wanted) : TextTools::guessRotations(sample, wanted);
        guesses->clear();
        for (const TextTools::KeyGuess &guess : found) {
            const QByteArray head = sample.left(200);
            const QByteArray out = xorMethod ? TextTools::xorBytes(head, QByteArray(1, char(guess.key))) : TextTools::rotate(head, guess.key);
            auto *item = new QTreeWidgetItem(guesses, {xorMethod ? QStringLiteral("%1").arg(guess.key, 2, 16, QLatin1Char('0')).toUpper()
                                                                 : QString::number(guess.key),
                                                       QStringLiteral("%1 %").arg(qRound(guess.score * 100)),
                                                       printable(out, 120).replace(QLatin1Char('\n'), QChar(0x21B5))});
            item->setData(0, Qt::UserRole, guess.key);
        }
        guesses->resizeColumnToContents(0);
        guesses->resizeColumnToContents(1);
        guesses->show();
        status->setText(found.empty() ? tr("No key gives a result with this text.") : tr("Click a key to use it."));
    });
    connect(guesses, &QTreeWidget::currentItemChanged, &dialog, [=](QTreeWidgetItem *item) {
        if (!item)
            return;
        const int value = item->data(0, Qt::UserRole).toInt();
        if (method->currentData().toInt() == Xor) {
            keyAsText->setChecked(false);
            key->setText(QStringLiteral("%1").arg(value, 2, 16, QLatin1Char('0')).toUpper());
        } else {
            shift->setValue(value);
        }
    });
    QByteArray result;
    const auto finish = [&] {
        QString why;
        const auto out = change(input, &why);
        if (!out) {
            status->setText(why);
            return false;
        }
        result = *out;
        m_host->setValue(QStringLiteral("decode/method"), method->currentData());
        m_host->setValue(QStringLiteral("decode/key"), key->text());
        m_host->setValue(QStringLiteral("decode/keyAsText"), keyAsText->isChecked());
        m_host->setValue(QStringLiteral("decode/shift"), shift->value());
        m_host->setValue(QStringLiteral("decode/alphabet"), alphabet->text());
        return true;
    };
    bool openTab = false;
    connect(buttons, &QDialogButtonBox::accepted, &dialog, [&] {
        if (finish())
            dialog.accept();
    });
    connect(open, &QPushButton::clicked, &dialog, [&] {
        if (finish()) {
            openTab = true;
            dialog.accept();
        }
    });
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    update();
    if (dialog.exec() != QDialog::Accepted)
        return;
    if (openTab) {
        m_host->openText(tr("decoded"), result, QString());
        return;
    }
    if (!editor->hasSelection())
        editor->setSelection(0, editor->size());
    if (!editor->replaceSelection(result))
        openResult(editor, result);
}

// ---------------------------------------------------------------- random text, date and time

void ConverterPlugin::randomText()
{
    TextTools::RandomTextOptions options;
    options.length = m_host->value(QStringLiteral("random/length"), 20).toInt();
    options.lower = m_host->value(QStringLiteral("random/lower"), true).toBool();
    options.upper = m_host->value(QStringLiteral("random/upper"), true).toBool();
    options.digits = m_host->value(QStringLiteral("random/digits"), true).toBool();
    options.symbols = m_host->value(QStringLiteral("random/symbols"), true).toBool();
    options.avoidLookAlikes = m_host->value(QStringLiteral("random/avoid"), false).toBool();

    QDialog dialog(m_host->window());
    dialog.setObjectName(QStringLiteral("randomTextDialog"));
    dialog.setWindowTitle(tr("Random Text"));
    auto *form = new QFormLayout(&dialog);
    auto *length = new QSpinBox(&dialog);
    length->setRange(1, 4096);
    length->setValue(options.length);
    form->addRow(tr("Length:"), length);
    auto *lower = new QCheckBox(tr("Lower case (a-z)"), &dialog);
    auto *upper = new QCheckBox(tr("Upper case (A-Z)"), &dialog);
    auto *digits = new QCheckBox(tr("Digits (0-9)"), &dialog);
    auto *symbols = new QCheckBox(tr("Symbols (!#$%...)"), &dialog);
    auto *avoid = new QCheckBox(tr("No look-alikes (0 O 1 l I)"), &dialog);
    lower->setChecked(options.lower);
    upper->setChecked(options.upper);
    digits->setChecked(options.digits);
    symbols->setChecked(options.symbols);
    avoid->setChecked(options.avoidLookAlikes);
    for (QCheckBox *box : {lower, upper, digits, symbols, avoid})
        form->addRow(QString(), box);
    auto *preview = new QLineEdit(&dialog);
    preview->setObjectName(QStringLiteral("randomTextPreview"));
    preview->setReadOnly(true);
    preview->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    form->addRow(tr("Preview:"), preview);
    form->addRow(QString(), new QLabel(tr("From the operating system's secure random source."), &dialog));
    const auto read = [&] {
        options.length = length->value();
        options.lower = lower->isChecked();
        options.upper = upper->isChecked();
        options.digits = digits->isChecked();
        options.symbols = symbols->isChecked();
        options.avoidLookAlikes = avoid->isChecked();
        preview->setText(TextTools::randomText(options));
    };
    read();
    for (QCheckBox *box : {lower, upper, digits, symbols, avoid})
        connect(box, &QCheckBox::toggled, &dialog, read);
    connect(length, &QSpinBox::valueChanged, &dialog, read);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Cancel, &dialog);
    QPushButton *insertButton = buttons->addButton(tr("Insert"), QDialogButtonBox::AcceptRole);
    insertButton->setDefault(true);
    QPushButton *again = buttons->addButton(tr("New"), QDialogButtonBox::ActionRole);
    QPushButton *copy = buttons->addButton(tr("Copy"), QDialogButtonBox::ActionRole);
    connect(again, &QPushButton::clicked, &dialog, read);
    connect(copy, &QPushButton::clicked, &dialog, [preview] { QApplication::clipboard()->setText(preview->text()); });
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    form->addRow(buttons);
    if (dialog.exec() != QDialog::Accepted)
        return;
    m_host->setValue(QStringLiteral("random/length"), options.length);
    m_host->setValue(QStringLiteral("random/lower"), options.lower);
    m_host->setValue(QStringLiteral("random/upper"), options.upper);
    m_host->setValue(QStringLiteral("random/digits"), options.digits);
    m_host->setValue(QStringLiteral("random/symbols"), options.symbols);
    m_host->setValue(QStringLiteral("random/avoid"), options.avoidLookAlikes);
    insert(preview->text());
}

void ConverterPlugin::dateTime(bool ask)
{
    QString format = m_host->value(QStringLiteral("dateTime/format"), QStringLiteral("iso")).toString();
    QString custom = m_host->value(QStringLiteral("dateTime/custom"), QStringLiteral("yyyy-MM-dd HH:mm")).toString();
    const QDateTime now = QDateTime::currentDateTime();
    if (ask) {
        QDialog dialog(m_host->window());
        dialog.setObjectName(QStringLiteral("dateTimeDialog"));
        dialog.setWindowTitle(tr("Date and Time"));
        auto *layout = new QVBoxLayout(&dialog);
        auto *list = new QListWidget(&dialog);
        list->setObjectName(QStringLiteral("dateTimeFormats"));
        const QStringList ids = TextTools::dateTimeFormats() << QStringLiteral("custom");
        for (const QString &id : ids) {
            auto *item = new QListWidgetItem(id == QLatin1String("custom") ? tr("Own format:") : TextTools::formatDateTime(id, now), list);
            item->setData(Qt::UserRole, id);
            if (id == format)
                list->setCurrentItem(item);
        }
        if (!list->currentItem())
            list->setCurrentRow(0);
        layout->addWidget(list);
        auto *own = new QLineEdit(custom, &dialog);
        own->setObjectName(QStringLiteral("dateTimeCustom"));
        own->setToolTip(tr("Qt date format, e.g. dd.MM.yyyy HH:mm:ss"));
        auto *ownPreview = new QLabel(&dialog);
        const auto update = [&] { ownPreview->setText(TextTools::formatDateTime(QStringLiteral("custom"), now, own->text())); };
        update();
        connect(own, &QLineEdit::textChanged, &dialog, [&] {
            update();
            list->setCurrentRow(list->count() - 1);
        });
        layout->addWidget(own);
        layout->addWidget(ownPreview);
        layout->addWidget(new QLabel(tr("\"Insert Date and Time\" uses the chosen format without asking."), &dialog));
        auto *buttons = new QDialogButtonBox(QDialogButtonBox::Cancel, &dialog);
        buttons->addButton(tr("Insert"), QDialogButtonBox::AcceptRole)->setDefault(true);
        connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
        connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
        connect(list, &QListWidget::itemDoubleClicked, &dialog, &QDialog::accept);
        layout->addWidget(buttons);
        if (dialog.exec() != QDialog::Accepted)
            return;
        format = list->currentItem()->data(Qt::UserRole).toString();
        custom = own->text();
        m_host->setValue(QStringLiteral("dateTime/format"), format);
        m_host->setValue(QStringLiteral("dateTime/custom"), custom);
    }
    insert(TextTools::formatDateTime(format, now, custom));
}

} // namespace wplus

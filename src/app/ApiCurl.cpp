#include "ApiCurl.h"

#include <QCoreApplication>
#include <QRegularExpression>
#include <QUrl>
#include <QUrlQuery>
#include <QUuid>

namespace wplus::ApiCurl {

namespace {

class CurlText
{
    Q_DECLARE_TR_FUNCTIONS(wplus::ApiCurl)
};

// cmd: ^X stands for X, ^ at the end of a line continues it.
QString removeCmdEscapes(const QString &text)
{
    QString out;
    out.reserve(text.size());
    for (qsizetype i = 0; i < text.size(); ++i) {
        if (text[i] == QLatin1Char('^') && i + 1 < text.size()) {
            ++i;
            if (text[i] == QLatin1Char('\n'))
                continue; // continuation
        }
        out += text[i];
    }
    return out;
}

} // namespace

QStringList split(const QString &input, QString *error)
{
    QString text = input;
    text.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
    // A cmd command (from a browser's "Copy as cURL (cmd)"): ^ escapes.
    static const QRegularExpression cmdStyle(QStringLiteral("\\^\"|\\^\\n"));
    if (cmdStyle.match(text).hasMatch())
        text = removeCmdEscapes(text);
    // PowerShell continuations.
    text.replace(QStringLiteral("`\n"), QStringLiteral(" "));

    QStringList words;
    QString word;
    bool inWord = false;
    for (qsizetype i = 0; i < text.size(); ++i) {
        const QChar c = text[i];
        if (c == QLatin1Char('\\') && i + 1 < text.size()) { // escape (and \ continuation)
            ++i;
            if (text[i] != QLatin1Char('\n')) {
                word += text[i];
                inWord = true;
            }
            continue;
        }
        if (c == QLatin1Char('\'')) {
            const qsizetype end = text.indexOf(QLatin1Char('\''), i + 1);
            if (end < 0) {
                if (error)
                    *error = CurlText::tr("A quote (') is not closed.");
                return {};
            }
            word += text.mid(i + 1, end - i - 1);
            inWord = true;
            i = end;
            continue;
        }
        if (c == QLatin1Char('$') && i + 1 < text.size() && text[i + 1] == QLatin1Char('\'')) { // $'...' (ANSI C)
            qsizetype j = i + 2;
            for (; j < text.size() && text[j] != QLatin1Char('\''); ++j) {
                if (text[j] == QLatin1Char('\\') && j + 1 < text.size()) {
                    const QChar e = text[++j];
                    if (e == QLatin1Char('n'))
                        word += QLatin1Char('\n');
                    else if (e == QLatin1Char('t'))
                        word += QLatin1Char('\t');
                    else if (e == QLatin1Char('r'))
                        word += QLatin1Char('\r');
                    else if (e == QLatin1Char('x') && j + 2 < text.size()) {
                        word += QChar(text.mid(j + 1, 2).toUShort(nullptr, 16));
                        j += 2;
                    } else
                        word += e;
                } else {
                    word += text[j];
                }
            }
            if (j >= text.size()) {
                if (error)
                    *error = CurlText::tr("A quote (') is not closed.");
                return {};
            }
            inWord = true;
            i = j;
            continue;
        }
        if (c == QLatin1Char('"')) {
            qsizetype j = i + 1;
            for (; j < text.size() && text[j] != QLatin1Char('"'); ++j) {
                if (text[j] == QLatin1Char('\\') && j + 1 < text.size()
                    && QStringLiteral("\"\\$`\n").contains(text[j + 1])) {
                    ++j;
                    if (text[j] == QLatin1Char('\n'))
                        continue;
                }
                word += text[j];
            }
            if (j >= text.size()) {
                if (error)
                    *error = CurlText::tr("A quote (\") is not closed.");
                return {};
            }
            inWord = true;
            i = j;
            continue;
        }
        if (c.isSpace()) {
            if (inWord)
                words << word;
            word.clear();
            inWord = false;
            continue;
        }
        word += c;
        inWord = true;
    }
    if (inWord)
        words << word;
    return words;
}

bool looksLikeCurl(const QString &text)
{
    static const QRegularExpression curl(QStringLiteral("^\\s*(\\$\\s*)?curl(\\.exe)?\\s"), QRegularExpression::CaseInsensitiveOption);
    return curl.match(text).hasMatch();
}

ParseResult parse(const QString &command)
{
    ParseResult result;
    QStringList words = split(command, &result.error);
    if (words.isEmpty()) {
        if (result.error.isEmpty())
            result.error = CurlText::tr("The text is empty.");
        return result;
    }
    if (words.first() == QLatin1String("$"))
        words.removeFirst();
    if (words.isEmpty() || !QStringList{QStringLiteral("curl"), QStringLiteral("curl.exe")}.contains(words.first(), Qt::CaseInsensitive)) {
        result.error = CurlText::tr("This is no curl command (it must start with curl).");
        return result;
    }
    words.removeFirst();

    ApiDefinition &d = result.definition;
    d.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    QString method;
    QString url;
    QStringList data;
    bool get = false;
    bool json = false;
    std::vector<std::pair<QString, QString>> headers;
    std::vector<ApiFormField> formFields; // -F
    QString bodyFile;                     // --data-binary @file

    // Options with a value; the long names map to the short ones where there are some.
    static const QStringList withValue{QStringLiteral("-X"), QStringLiteral("-H"), QStringLiteral("-d"),  QStringLiteral("-u"),
                                       QStringLiteral("-A"), QStringLiteral("-e"), QStringLiteral("-b"),  QStringLiteral("-F"),
                                       QStringLiteral("-o"), QStringLiteral("-m"), QStringLiteral("-x"),  QStringLiteral("-c"),
                                       QStringLiteral("-T"), QStringLiteral("-w"), QStringLiteral("-E"),  QStringLiteral("-r")};
    static const QHash<QString, QString> longToShort{
        {QStringLiteral("--request"), QStringLiteral("-X")},   {QStringLiteral("--header"), QStringLiteral("-H")},
        {QStringLiteral("--data"), QStringLiteral("-d")},      {QStringLiteral("--data-ascii"), QStringLiteral("-d")},
        {QStringLiteral("--data-raw"), QStringLiteral("-d")},  {QStringLiteral("--data-binary"), QStringLiteral("-d")},
        {QStringLiteral("--user"), QStringLiteral("-u")},      {QStringLiteral("--user-agent"), QStringLiteral("-A")},
        {QStringLiteral("--referer"), QStringLiteral("-e")},   {QStringLiteral("--cookie"), QStringLiteral("-b")},
        {QStringLiteral("--form"), QStringLiteral("-F")},      {QStringLiteral("--output"), QStringLiteral("-o")},
        {QStringLiteral("--max-time"), QStringLiteral("-m")},  {QStringLiteral("--proxy"), QStringLiteral("-x")},
        {QStringLiteral("--get"), QStringLiteral("-G")},       {QStringLiteral("--head"), QStringLiteral("-I")},
        {QStringLiteral("--insecure"), QStringLiteral("-k")},  {QStringLiteral("--location"), QStringLiteral("-L")},
        {QStringLiteral("--silent"), QStringLiteral("-s")},    {QStringLiteral("--show-error"), QStringLiteral("-S")},
        {QStringLiteral("--verbose"), QStringLiteral("-v")},   {QStringLiteral("--include"), QStringLiteral("-i")},
        {QStringLiteral("--fail"), QStringLiteral("-f")},      {QStringLiteral("--upload-file"), QStringLiteral("-T")},
        {QStringLiteral("--cert"), QStringLiteral("-E")},      {QStringLiteral("--range"), QStringLiteral("-r")}};
    static const QStringList longWithValue{QStringLiteral("--url"), QStringLiteral("--json"), QStringLiteral("--data-urlencode"),
                                           QStringLiteral("--connect-timeout"), QStringLiteral("--cacert"), QStringLiteral("--key"),
                                           QStringLiteral("--retry"), QStringLiteral("--limit-rate"),
                                           QStringLiteral("--form-string")};

    const auto warn = [&result](const QString &text) {
        if (!result.warnings.contains(text))
            result.warnings << text;
    };

    for (qsizetype i = 0; i < words.size(); ++i) {
        QString option = words[i];
        QString value;
        bool hasValue = false;
        if (option.startsWith(QLatin1String("--"))) {
            if (const qsizetype eq = option.indexOf(QLatin1Char('=')); eq > 2 && !longToShort.contains(option)) {
                value = option.mid(eq + 1); // --url=https://...
                option = option.left(eq);
                hasValue = true;
            }
            if (longToShort.contains(option)) {
                const QString longName = option;
                option = longToShort.value(option);
                if (longName == QLatin1String("--data-urlencode"))
                    option = QStringLiteral("--data-urlencode");
            }
        } else if (option.startsWith(QLatin1Char('-')) && option.size() > 2) {
            const QString first = option.left(2);
            if (withValue.contains(first)) { // -XPOST, -H'..'
                value = option.mid(2);
                option = first;
                hasValue = true;
            } else { // -sSL: several flags; one that takes a value takes the rest of the word (-sSLXPUT)
                QStringList flags;
                for (qsizetype k = 1; k < option.size(); ++k) {
                    const QString flag = QStringLiteral("-") + option[k];
                    if (withValue.contains(flag) && k + 1 < option.size()) {
                        flags << flag + option.mid(k + 1);
                        break;
                    }
                    flags << flag;
                }
                for (qsizetype k = 0; k < flags.size(); ++k)
                    words.insert(i + 1 + k, flags[k]);
                continue;
            }
        }
        const bool needsValue = withValue.contains(option) || longWithValue.contains(option) || option == QLatin1String("--data-urlencode");
        if (needsValue && !hasValue) {
            if (i + 1 >= words.size()) {
                result.error = CurlText::tr("The option %1 needs a value.").arg(option);
                return result;
            }
            value = words[++i];
        }

        if (!option.startsWith(QLatin1Char('-'))) {
            if (url.isEmpty())
                url = option;
            else
                warn(CurlText::tr("Only one URL is used: %1").arg(option));
        } else if (option == QLatin1String("--url")) {
            url = value;
        } else if (option == QLatin1String("-X")) {
            method = value.toUpper();
        } else if (option == QLatin1String("-H")) {
            const qsizetype colon = value.indexOf(QLatin1Char(':'));
            if (colon > 0)
                headers.emplace_back(value.left(colon).trimmed(), value.mid(colon + 1).trimmed());
            else if (value.endsWith(QLatin1Char(';')))
                headers.emplace_back(value.chopped(1).trimmed(), QString()); // "Name;" sends an empty header
        } else if (option == QLatin1String("-d") || option == QLatin1String("--data-urlencode")) {
            if (value.startsWith(QLatin1Char('@')) && option == QLatin1String("-d")) {
                // A file as the body: sent as it is (curl -d also drops line breaks; w+ does not).
                bodyFile = value.mid(1);
                continue;
            }
            data << (option == QLatin1String("--data-urlencode") && value.contains(QLatin1Char('='))
                         ? value.section(QLatin1Char('='), 0, 0) + QLatin1Char('=')
                               + QString::fromUtf8(QUrl::toPercentEncoding(value.section(QLatin1Char('='), 1)))
                         : value);
        } else if (option == QLatin1String("--json")) {
            data << value;
            json = true;
        } else if (option == QLatin1String("-u")) {
            headers.emplace_back(QStringLiteral("Authorization"), QStringLiteral("Basic ") + QString::fromLatin1(value.toUtf8().toBase64()));
        } else if (option == QLatin1String("-A")) {
            headers.emplace_back(QStringLiteral("User-Agent"), value);
        } else if (option == QLatin1String("-e")) {
            headers.emplace_back(QStringLiteral("Referer"), value);
        } else if (option == QLatin1String("-b")) {
            headers.emplace_back(QStringLiteral("Cookie"), value);
        } else if (option == QLatin1String("-m")) {
            d.timeoutSeconds = std::clamp(int(value.toDouble() + 0.999), 1, 3600);
        } else if (option == QLatin1String("-G")) {
            get = true;
        } else if (option == QLatin1String("-I")) {
            method = QStringLiteral("HEAD");
        } else if (option == QLatin1String("-k")) {
            warn(CurlText::tr("-k (accept invalid certificates) is not taken over yet; it comes with the certificate settings."));
        } else if (option == QLatin1String("-F") || option == QLatin1String("--form-string")) {
            // name=value, name=@file[;type=...][;filename=...], name=<file (its content as the value).
            const qsizetype equals = value.indexOf(QLatin1Char('='));
            if (equals <= 0) {
                warn(CurlText::tr("The form field %1 has no name.").arg(value));
                continue;
            }
            ApiFormField field;
            field.name = value.left(equals);
            QString rest = value.mid(equals + 1);
            if (option == QLatin1String("-F") && (rest.startsWith(QLatin1Char('@')) || rest.startsWith(QLatin1Char('<')))) {
                if (rest.startsWith(QLatin1Char('<')))
                    warn(CurlText::tr("%1: the content of a file as a text field is sent as a file part.").arg(field.name));
                const QStringList parts = rest.mid(1).split(QLatin1Char(';'));
                field.file = true;
                field.value = parts.first();
                for (const QString &part : parts.mid(1))
                    if (part.startsWith(QLatin1String("type=")))
                        field.contentType = part.mid(5);
            } else {
                if (option == QLatin1String("-F") && rest.contains(QLatin1String(";type=")))
                    rest = rest.left(rest.indexOf(QLatin1String(";type=")));
                field.value = rest;
            }
            formFields.push_back(field);
        } else if (option == QLatin1String("-x")) {
            warn(CurlText::tr("-x (proxy) is not taken over yet; it comes with the proxy settings."));
        } else if (option == QLatin1String("-o")) {
            warn(CurlText::tr("-o (output file) is ignored: the answer opens as a document."));
        } else if (option == QLatin1String("-T") || option == QLatin1String("-E") || option == QLatin1String("--cacert")
                   || option == QLatin1String("--key")) {
            warn(CurlText::tr("%1 is not supported yet.").arg(option));
        } else if (QStringList{QStringLiteral("-L"), QStringLiteral("-s"), QStringLiteral("-S"), QStringLiteral("-v"), QStringLiteral("-i"),
                               QStringLiteral("-f"), QStringLiteral("--compressed"), QStringLiteral("--connect-timeout"),
                               QStringLiteral("--retry"), QStringLiteral("--limit-rate"), QStringLiteral("-c"), QStringLiteral("-w"),
                               QStringLiteral("-r"), QStringLiteral("--http1.1"), QStringLiteral("--http2"), QStringLiteral("-#")}
                       .contains(option)) {
            // Ignored: w+ follows redirects and decompresses anyway; the rest is about output.
        } else {
            warn(CurlText::tr("Unknown option %1 is ignored.").arg(option));
        }
    }

    if (url.isEmpty()) {
        result.error = CurlText::tr("The command has no URL.");
        return result;
    }
    if (!url.contains(QStringLiteral("://")))
        url.prepend(QStringLiteral("https://")); // curl assumes http, but most APIs want https
    // Data: the body, or with -G the query.
    const QString joined = data.join(QLatin1Char('&'));
    if (get && !data.isEmpty()) {
        url += (url.contains(QLatin1Char('?')) ? QLatin1Char('&') : QLatin1Char('?')) + joined;
        if (method.isEmpty())
            method = QStringLiteral("GET");
    } else if (!data.isEmpty()) {
        d.body = json ? data.join(QString()) : joined;
        if (method.isEmpty())
            method = QStringLiteral("POST");
    }
    if (!formFields.empty()) {
        d.bodyKind = ApiDefinition::BodyKind::Multipart;
        d.formFields = formFields;
        if (!data.isEmpty() && !get)
            warn(CurlText::tr("-d and -F together: the -d data was kept in the text body, -F is sent."));
        if (!bodyFile.isEmpty())
            warn(CurlText::tr("-F is sent; the file %1 is not.").arg(bodyFile));
        if (method.isEmpty())
            method = QStringLiteral("POST");
    } else if (!bodyFile.isEmpty()) {
        d.bodyKind = ApiDefinition::BodyKind::Binary;
        d.bodyFile = bodyFile;
        if (!data.isEmpty())
            warn(CurlText::tr("Only the file %1 is sent; the other data was kept in the text body.").arg(bodyFile));
        if (method.isEmpty())
            method = QStringLiteral("POST");
    }
    d.method = method.isEmpty() ? QStringLiteral("GET") : method;
    d.url = url;
    // The content type has its own field; without one curl sends form data.
    d.contentType = json ? QStringLiteral("application/json")
                    : d.bodyKind == ApiDefinition::BodyKind::Binary ? QString() // guessed from the file unless a header says
                    : !data.isEmpty() && !get ? QStringLiteral("application/x-www-form-urlencoded")
                                              : d.contentType;
    for (const auto &[name, value] : headers) {
        if (name.compare(QLatin1String("content-type"), Qt::CaseInsensitive) == 0)
            d.contentType = value;
        else
            d.headers.emplace_back(name, value);
    }
    if (json && std::none_of(d.headers.begin(), d.headers.end(), [](const auto &h) {
            return h.first.compare(QLatin1String("accept"), Qt::CaseInsensitive) == 0;
        }))
        d.headers.emplace_back(QStringLiteral("Accept"), QStringLiteral("application/json"));
    if (!ApiDefinition::methods().contains(d.method)) {
        warn(CurlText::tr("The method %1 is not supported; GET is used.").arg(d.method));
        d.method = QStringLiteral("GET");
    }
    if (!d.hasBody() && !d.body.isEmpty() && !get)
        warn(CurlText::tr("%1 sends no body in w+; the data was kept in the body field.").arg(d.method));
    // A name from the URL: "GET /users/1".
    const QUrl parsed(url);
    d.name = QStringLiteral("%1 %2").arg(d.method, parsed.path().isEmpty() ? parsed.host() : parsed.path());
    result.ok = true;
    return result;
}

QString toCommand(const ApiDefinition &d)
{
    const auto quote = [](const QString &text) {
        QString quoted = text;
        quoted.replace(QLatin1Char('\''), QStringLiteral("'\\''"));
        return QLatin1Char('\'') + quoted + QLatin1Char('\'');
    };
    // The first line: method and URL, as in API documentation; then one option per line.
    QString first = QStringLiteral("curl");
    if (d.method == QLatin1String("HEAD"))
        first += QStringLiteral(" -I");
    else if (d.method != QLatin1String("GET"))
        first += QStringLiteral(" -X ") + d.method;
    first += QLatin1Char(' ') + quote(d.url);
    QStringList parts{first};
    for (const auto &[name, value] : d.headers)
        parts << QStringLiteral("-H ") + quote(QStringLiteral("%1: %2").arg(name, value));
    if (d.hasBody()) {
        switch (d.bodyKind) {
        case ApiDefinition::BodyKind::Raw:
            if (!d.body.isEmpty()) {
                parts << QStringLiteral("-H ") + quote(QStringLiteral("Content-Type: %1").arg(d.contentType));
                parts << QStringLiteral("--data-raw ") + quote(d.body);
            }
            break;
        case ApiDefinition::BodyKind::Form:
            for (const ApiFormField &f : d.formFields)
                parts << QStringLiteral("--data-urlencode ") + quote(QStringLiteral("%1=%2").arg(f.name, f.value));
            break;
        case ApiDefinition::BodyKind::Multipart:
            for (const ApiFormField &f : d.formFields) {
                if (f.file)
                    parts << QStringLiteral("-F ")
                                 + quote(QStringLiteral("%1=@%2").arg(f.name, f.value)
                                         + (f.contentType.isEmpty() ? QString() : QStringLiteral(";type=") + f.contentType));
                else if (f.value.startsWith(QLatin1Char('@')) || f.value.startsWith(QLatin1Char('<')))
                    parts << QStringLiteral("--form-string ") + quote(QStringLiteral("%1=%2").arg(f.name, f.value));
                else
                    parts << QStringLiteral("-F ") + quote(QStringLiteral("%1=%2").arg(f.name, f.value));
            }
            break;
        case ApiDefinition::BodyKind::Binary:
            if (!d.contentType.isEmpty())
                parts << QStringLiteral("-H ") + quote(QStringLiteral("Content-Type: %1").arg(d.contentType));
            parts << QStringLiteral("--data-binary ") + quote(QLatin1Char('@') + d.bodyFile);
            break;
        }
    }
    if (d.timeoutSeconds != 30)
        parts << QStringLiteral("--max-time %1").arg(d.timeoutSeconds);
    return parts.join(QStringLiteral(" \\\n  "));
}

} // namespace wplus::ApiCurl

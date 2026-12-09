#include "CliClient.h"

#include "CliSpec.h"
#include "SingleInstance.h"

#include "wplus_version.h"

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QProcess>
#include <QStandardPaths>
#include <QTextStream>
#include <QThread>

#include <cstdio>

namespace wplus::cli {

namespace {

void write(FILE *stream, const QString &text)
{
    const QByteArray bytes = text.toUtf8();
    std::fwrite(bytes.constData(), 1, size_t(bytes.size()), stream);
    std::fflush(stream);
}

QString readStandardInput()
{
    QFile input;
    if (!input.open(stdin, QIODevice::ReadOnly))
        return {};
    return QString::fromUtf8(input.readAll());
}

// One line of standard input (MCP); nullopt at its end.
std::optional<QByteArray> readLine()
{
    QByteArray line;
    for (int c = std::fgetc(stdin); c != EOF; c = std::fgetc(stdin)) {
        if (c == '\n')
            return line;
        line.append(char(c));
    }
    if (line.isEmpty())
        return std::nullopt;
    return line;
}

// The local answers (help, commands, version).
int runLocal(const Parsed &parsed)
{
    const Command &command = *parsed.command;
    QString out;
    if (command.id == QLatin1String("help"))
        out = helpText(parsed.helpTopic);
    else if (command.id == QLatin1String("version"))
        out = parsed.json ? QString::fromUtf8(QJsonDocument(QJsonObject{{QStringLiteral("ok"), true},
                                                                      {QStringLiteral("result"),
                                                                       QJsonObject{{QStringLiteral("version"), QStringLiteral(WPLUS_VERSION)},
                                                                                   {QStringLiteral("build"), WPLUS_BUILD_NUMBER}}}})
                                                          .toJson(QJsonDocument::Compact))
                                + QLatin1Char('\n')
                          : versionText();
    else if (parsed.args.value(QStringLiteral("markdown")).toBool())
        out = markdown();
    else if (parsed.json)
        out = QString::fromUtf8(QJsonDocument(schema()).toJson(QJsonDocument::Indented));
    else
        out = helpText();
    if (out.startsWith(QLatin1String("Unknown command"))) {
        write(stderr, out);
        return ExitUsage;
    }
    write(stdout, out);
    return ExitOk;
}

// Sends one request to w+ (the headless one with --headless), starting it when it does not run.
// `failure` says why there is no answer.
std::optional<QJsonObject> exchange(const Parsed &parsed, const QJsonObject &request, const QString &program, QString *failure,
                                    const std::function<void(const QJsonObject &)> &onEvent = {})
{
    const QString name = parsed.headless ? headlessInstanceName() : instanceName();
    const bool streams = parsed.command && parsed.command->streams;
    const auto send = [&](bool *reached) {
        return streams ? SingleInstance::streamCommand(request, name, onEvent, reached)
                       : SingleInstance::sendCommand(request, name, parsed.timeoutMs, reached);
    };
    bool reached = false;
    std::optional<QJsonObject> answer = send(&reached);
    if (!answer && !reached && !parsed.noStart) {
        // Start w+ (with its session, as a double click would; or the headless one) and wait until
        // it listens. Its own output (Qt's messages) must not end up in this command's answer.
        QProcess starter;
        starter.setProgram(program);
        if (parsed.headless)
            starter.setArguments({QStringLiteral("--headless")});
        starter.setStandardOutputFile(QProcess::nullDevice());
        starter.setStandardErrorFile(QProcess::nullDevice());
        if (!starter.startDetached()) {
            *failure = QStringLiteral("could not start %1").arg(QDir::toNativeSeparators(program));
            return std::nullopt;
        }
        QElapsedTimer clock;
        clock.start();
        while (!answer && !reached && clock.elapsed() < std::min(parsed.timeoutMs, 30000)) {
            QThread::msleep(100);
            answer = send(&reached);
        }
    }
    if (!answer)
        *failure = reached ? QStringLiteral("w+ did not answer in time.")
                           : parsed.headless ? QStringLiteral("no headless w+ is running (it starts without --no-start).")
                                             : QStringLiteral("no w+ is running (it starts without --no-start).");
    return answer;
}

QJsonObject requestOf(const Parsed &parsed)
{
    return {{QStringLiteral("command"), parsed.command->id}, {QStringLiteral("args"), parsed.args}, {QStringLiteral("cwd"), QDir::currentPath()}};
}

int exitCodeOf(const QJsonObject &answer)
{
    if (answer.value(QStringLiteral("ok")).toBool())
        return ExitOk;
    return answer.value(QStringLiteral("refused")).toBool() ? ExitRefused : ExitFailed;
}

QString eventLine(const QJsonObject &event)
{
    QString line = event.value(QStringLiteral("time")).toString() + QLatin1Char(' ') + event.value(QStringLiteral("event")).toString();
    for (auto it = event.begin(); it != event.end(); ++it) {
        if (it.key() == QLatin1String("event") || it.key() == QLatin1String("time"))
            continue;
        const QJsonValue value = it.value();
        const QString text = value.isString() ? value.toString()
                             : value.isDouble() ? QString::number(value.toDouble(), 'g', 15)
                             : value.isBool()   ? (value.toBool() ? QStringLiteral("true") : QStringLiteral("false"))
                                                : QString::fromUtf8(QJsonDocument(value.toObject()).toJson(QJsonDocument::Compact));
        line += QStringLiteral("  %1=%2").arg(it.key(), text);
    }
    return line + QLatin1Char('\n');
}

int runParsed(const Parsed &parsed, const QString &program);

// "wplus batch": each line a command line of its own.
int runBatch(const Parsed &parsed, const QString &program)
{
    const QString file = parsed.args.value(QStringLiteral("file")).toString();
    QString text;
    if (file == QLatin1String("-")) {
        text = readStandardInput();
    } else {
        QFile input(file);
        if (!input.open(QIODevice::ReadOnly)) {
            write(stderr, QStringLiteral("wplus: cannot read %1\n").arg(QDir::toNativeSeparators(file)));
            return ExitFailed;
        }
        text = QString::fromUtf8(input.readAll());
    }
    const bool keepGoing = parsed.args.value(QStringLiteral("keep-going")).toBool();
    QStringList globals;
    if (parsed.json)
        globals << QStringLiteral("--json");
    if (parsed.noStart)
        globals << QStringLiteral("--no-start");
    if (parsed.headless)
        globals << QStringLiteral("--headless");
    globals << QStringLiteral("--timeout") << QString::number(parsed.timeoutMs / 1000);
    int first = ExitOk;
    const QStringList lines = text.split(QLatin1Char('\n'));
    for (int number = 0; number < lines.size(); ++number) {
        const QString line = lines[number].trimmed();
        if (line.isEmpty() || line.startsWith(QLatin1Char('#')))
            continue;
        const Parsed one = parse(QProcess::splitCommand(line) + globals, {}); // standard input is the batch itself
        int code = ExitOk;
        if (!one.error.isEmpty()) {
            write(stderr, QStringLiteral("wplus: line %1: %2\n").arg(number + 1).arg(one.error));
            code = ExitUsage;
        } else if (one.command->id == QLatin1String("batch") || one.command->id == QLatin1String("mcp")
                   || one.command->id == QLatin1String("watch")) {
            write(stderr, QStringLiteral("wplus: line %1: \"%2\" cannot run in a batch.\n").arg(number + 1).arg(one.command->words()));
            code = ExitUsage;
        } else {
            code = runParsed(one, program);
        }
        if (code != ExitOk && first == ExitOk)
            first = code;
        if (code != ExitOk && !keepGoing)
            break;
    }
    return first;
}

// "wplus mcp": the Model Context Protocol over standard input/output. Every command
// that w+ answers is a tool; a tool call is one request with the same rules as the command line.
int runMcp(const Parsed &parsed, const QString &program)
{
    const auto send = [](const QJsonObject &message) {
        write(stdout, QString::fromUtf8(QJsonDocument(message).toJson(QJsonDocument::Compact)) + QLatin1Char('\n'));
    };
    const auto answer = [&](const QJsonValue &id, const QJsonObject &result) {
        send({{QStringLiteral("jsonrpc"), QStringLiteral("2.0")}, {QStringLiteral("id"), id}, {QStringLiteral("result"), result}});
    };
    const auto error = [&](const QJsonValue &id, int code, const QString &text) {
        send({{QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
              {QStringLiteral("id"), id},
              {QStringLiteral("error"), QJsonObject{{QStringLiteral("code"), code}, {QStringLiteral("message"), text}}}});
    };
    const QStringList only = parsed.args.value(QStringLiteral("tools")).toString().split(QLatin1Char(','), Qt::SkipEmptyParts);
    while (const std::optional<QByteArray> line = readLine()) {
        if (line->trimmed().isEmpty())
            continue;
        QJsonParseError parseError;
        const QJsonDocument document = QJsonDocument::fromJson(*line, &parseError);
        if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
            error(QJsonValue::Null, -32700, QStringLiteral("Parse error"));
            continue;
        }
        const QJsonObject message = document.object();
        const QString method = message.value(QStringLiteral("method")).toString();
        const QJsonValue id = message.value(QStringLiteral("id"));
        const bool notification = !message.contains(QStringLiteral("id"));
        if (notification)
            continue; // notifications/initialized, cancelled: nothing to answer
        if (method == QLatin1String("initialize")) {
            const QString version = message.value(QStringLiteral("params")).toObject().value(QStringLiteral("protocolVersion")).toString();
            answer(id, {{QStringLiteral("protocolVersion"), version.isEmpty() ? QStringLiteral("2025-06-18") : version},
                        {QStringLiteral("capabilities"), QJsonObject{{QStringLiteral("tools"), QJsonObject{}}}},
                        {QStringLiteral("serverInfo"),
                         QJsonObject{{QStringLiteral("name"), QStringLiteral("wplus")}, {QStringLiteral("version"), QStringLiteral(WPLUS_VERSION)}}},
                        {QStringLiteral("instructions"),
                         QStringLiteral("The tools work on the documents open in the w+ editor%1. Lines and columns count from 1. "
                                        "Changes that need the user's consent are asked for in w+; prefer \"propose\" for edits the "
                                        "user should review, and \"point\" to show the user a place.")
                             .arg(parsed.headless ? QStringLiteral(" (a headless w+ of its own, no window)") : QString())}});
        } else if (method == QLatin1String("ping")) {
            answer(id, {});
        } else if (method == QLatin1String("tools/list")) {
            answer(id, {{QStringLiteral("tools"), mcpTools(only)}});
        } else if (method == QLatin1String("tools/call")) {
            const QJsonObject params = message.value(QStringLiteral("params")).toObject();
            QString problem;
            Parsed call = parsed;
            call.json = true;
            call.args = {};
            call.command = mcpCommand(params.value(QStringLiteral("name")).toString(), params.value(QStringLiteral("arguments")).toObject(),
                                      &call.args, &problem, only);
            if (!call.command) {
                answer(id, {{QStringLiteral("content"), QJsonArray{QJsonObject{{QStringLiteral("type"), QStringLiteral("text")},
                                                                                {QStringLiteral("text"), problem}}}},
                            {QStringLiteral("isError"), true}});
                continue;
            }
            QString failure;
            const std::optional<QJsonObject> reply = exchange(call, requestOf(call), program, &failure);
            const bool ok = reply && reply->value(QStringLiteral("ok")).toBool();
            const QString text = !reply ? failure
                                 : ok   ? formatText(reply->value(QStringLiteral("result")))
                                        : reply->value(QStringLiteral("error")).toString();
            QJsonObject result{{QStringLiteral("content"),
                                QJsonArray{QJsonObject{{QStringLiteral("type"), QStringLiteral("text")}, {QStringLiteral("text"), text}}}},
                               {QStringLiteral("isError"), !ok}};
            if (ok && reply->value(QStringLiteral("result")).isObject())
                result.insert(QStringLiteral("structuredContent"), reply->value(QStringLiteral("result")));
            answer(id, result);
        } else {
            error(id, -32601, QStringLiteral("Method not found: %1").arg(method));
        }
    }
    return ExitOk;
}

int runParsed(const Parsed &parsed, const QString &program)
{
    const Command &command = *parsed.command;
    if (command.local) {
        if (command.id == QLatin1String("batch"))
            return runBatch(parsed, program);
        if (command.id == QLatin1String("mcp"))
            return runMcp(parsed, program);
        return runLocal(parsed);
    }
    if (command.id == QLatin1String("screenshot") && !parsed.json && !parsed.args.contains(QStringLiteral("file"))) {
        write(stderr, QStringLiteral("wplus: \"wplus screenshot\" needs --file (or --json for the picture in the answer).\n"));
        return ExitUsage;
    }
    QString failure;
    const std::optional<QJsonObject> answer = exchange(parsed, requestOf(parsed), program, &failure, [&](const QJsonObject &event) {
        write(stdout, parsed.json ? QString::fromUtf8(QJsonDocument(event).toJson(QJsonDocument::Compact)) + QLatin1Char('\n')
                                  : eventLine(event));
    });
    if (!answer) {
        write(stderr, QStringLiteral("wplus: ") + failure + QLatin1Char('\n'));
        return ExitUnreachable;
    }
    const bool ok = answer->value(QStringLiteral("ok")).toBool();
    if (parsed.json) {
        write(stdout, QString::fromUtf8(QJsonDocument(*answer).toJson(QJsonDocument::Compact)) + QLatin1Char('\n'));
    } else if (ok) {
        write(stdout, formatText(answer->value(QStringLiteral("result"))));
    } else {
        write(stderr, QStringLiteral("wplus: ") + answer->value(QStringLiteral("error")).toString() + QLatin1Char('\n'));
    }
    return exitCodeOf(*answer);
}

} // namespace

QString instanceName()
{
    // The same folder AppSettings::dataDirectory() gives the window.
    const QString portable = QCoreApplication::applicationDirPath() + QStringLiteral("/data");
    const QString data = QFileInfo(portable).isDir() ? QFileInfo(portable).absoluteFilePath()
                                                     : QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    return SingleInstance::defaultName(data);
}

QString headlessInstanceName()
{
    return instanceName() + QStringLiteral("-headless");
}

QString versionText()
{
    return QStringLiteral("w+ %1\n").arg(QStringLiteral(WPLUS_VERSION_FULL));
}

int run(const QStringList &arguments, const QString &program)
{
    const Parsed parsed = parse(arguments, readStandardInput);
    if (!parsed.error.isEmpty()) {
        write(stderr, QStringLiteral("wplus: ") + parsed.error + QLatin1Char('\n'));
        return ExitUsage;
    }
    return runParsed(parsed, program);
}

} // namespace wplus::cli

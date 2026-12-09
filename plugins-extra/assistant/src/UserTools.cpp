#include "UserTools.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>

namespace assistant {

namespace {

std::optional<UserTool> parseTool(const QJsonObject &object, const QString &file, QStringList *problems)
{
    const auto problem = [&](const QString &text) {
        if (problems)
            problems->append(QStringLiteral("%1: %2").arg(QFileInfo(file).fileName(), text));
        return std::nullopt;
    };
    UserTool tool;
    tool.file = file;
    tool.name = object.value(QStringLiteral("name")).toString().trimmed();
    static const QRegularExpression valid(QStringLiteral("^[A-Za-z0-9_-]{1,64}$"));
    if (!valid.match(tool.name).hasMatch())
        return problem(QStringLiteral("\"%1\" is no valid tool name (letters, digits, _ and -, at most 64)").arg(tool.name));
    tool.description = object.value(QStringLiteral("description")).toString().trimmed();
    if (tool.description.isEmpty())
        return problem(QStringLiteral("%1 has no description").arg(tool.name));

    const QJsonObject parameters = object.value(QStringLiteral("parameters")).toObject();
    QJsonObject properties;
    for (auto it = parameters.begin(); it != parameters.end(); ++it) {
        QJsonObject property = it.value().isObject() ? it.value().toObject() : QJsonObject{};
        if (!property.contains(QStringLiteral("type")))
            property.insert(QStringLiteral("type"), QStringLiteral("string"));
        properties.insert(it.key(), property);
    }
    QJsonArray required;
    for (const QJsonValue &name : object.value(QStringLiteral("required")).toArray())
        if (parameters.contains(name.toString()))
            required.append(name);
    tool.inputSchema = {{QStringLiteral("type"), QStringLiteral("object")},
                        {QStringLiteral("properties"), properties},
                        {QStringLiteral("required"), required},
                        {QStringLiteral("additionalProperties"), false}};
    if (const QJsonValue confirm = object.value(QStringLiteral("confirm")); confirm.isBool())
        tool.confirm = confirm.toBool();

    const bool hasRequest = object.contains(QStringLiteral("request"));
    const bool hasApi = object.contains(QStringLiteral("api"));
    const bool hasCommand = object.contains(QStringLiteral("command"));
    if (int(hasRequest) + int(hasApi) + int(hasCommand) != 1)
        return problem(QStringLiteral("%1 needs exactly one of \"request\", \"api\" and \"command\"").arg(tool.name));
    if (hasCommand) {
        tool.kind = UserTool::Kind::Command;
        tool.command = object.value(QStringLiteral("command")).toString().trimmed();
        if (tool.command.isEmpty())
            return problem(QStringLiteral("%1: the command is empty").arg(tool.name));
    } else if (hasApi) {
        tool.kind = UserTool::Kind::Api;
        tool.api = object.value(QStringLiteral("api")).toString().trimmed();
        if (tool.api.isEmpty())
            return problem(QStringLiteral("%1: \"api\" names no request").arg(tool.name));
    } else {
        tool.kind = UserTool::Kind::Request;
        const QJsonObject request = object.value(QStringLiteral("request")).toObject();
        tool.method = request.value(QStringLiteral("method")).toString(QStringLiteral("GET")).trimmed().toUpper();
        static const QStringList methods{QStringLiteral("GET"),   QStringLiteral("POST"),   QStringLiteral("PUT"),
                                         QStringLiteral("PATCH"), QStringLiteral("DELETE"), QStringLiteral("HEAD")};
        if (!methods.contains(tool.method))
            return problem(QStringLiteral("%1: unknown method %2").arg(tool.name, tool.method));
        tool.url = request.value(QStringLiteral("url")).toString().trimmed();
        if (tool.url.isEmpty())
            return problem(QStringLiteral("%1: the request has no URL").arg(tool.name));
        const QJsonValue headers = request.value(QStringLiteral("headers"));
        if (headers.isObject()) {
            const QJsonObject map = headers.toObject();
            for (auto it = map.begin(); it != map.end(); ++it)
                tool.headers << it.key() + QStringLiteral(": ") + it.value().toString();
        } else {
            for (const QJsonValue &header : headers.toArray())
                tool.headers << header.toString();
        }
        const QJsonValue body = request.value(QStringLiteral("body"));
        tool.body = body.isString() ? body.toString()
                    : body.isUndefined() || body.isNull() ? QString()
                                                           : QString::fromUtf8(QJsonDocument(body.isArray() ? QJsonDocument(body.toArray())
                                                                                                            : QJsonDocument(body.toObject()))
                                                                                   .toJson(QJsonDocument::Indented));
        tool.contentType = request.value(QStringLiteral("contentType")).toString(QStringLiteral("application/json"));
    }
    return tool;
}

} // namespace

std::vector<UserTool> parseUserTools(const QByteArray &json, const QString &file, const QStringList &reserved, QStringList *problems)
{
    std::vector<UserTool> tools;
    QJsonParseError error;
    const QJsonDocument document = QJsonDocument::fromJson(json, &error);
    if (error.error != QJsonParseError::NoError) {
        if (problems)
            problems->append(QStringLiteral("%1: %2 (at %3)").arg(QFileInfo(file).fileName(), error.errorString()).arg(error.offset));
        return tools;
    }
    QJsonArray list;
    if (document.isArray())
        list = document.array();
    else if (document.object().contains(QStringLiteral("tools")))
        list = document.object().value(QStringLiteral("tools")).toArray();
    else
        list.append(document.object());
    QStringList taken = reserved;
    for (const QJsonValue &value : list) {
        std::optional<UserTool> tool = parseTool(value.toObject(), file, problems);
        if (!tool)
            continue;
        if (taken.contains(tool->name)) {
            if (problems)
                problems->append(QStringLiteral("%1: the name %2 is taken").arg(QFileInfo(file).fileName(), tool->name));
            continue;
        }
        taken << tool->name;
        tools.push_back(std::move(*tool));
    }
    return tools;
}

std::vector<UserTool> loadUserTools(const QString &folder, const QStringList &reserved, QStringList *problems)
{
    std::vector<UserTool> tools;
    if (folder.isEmpty())
        return tools;
    QStringList taken = reserved;
    const QDir dir(folder);
    for (const QFileInfo &info : dir.entryInfoList({QStringLiteral("*.json")}, QDir::Files, QDir::Name)) {
        QFile file(info.absoluteFilePath());
        if (!file.open(QIODevice::ReadOnly) || file.size() > 1024 * 1024) {
            if (problems)
                problems->append(QStringLiteral("%1: cannot be read").arg(info.fileName()));
            continue;
        }
        for (UserTool &tool : parseUserTools(file.readAll(), info.absoluteFilePath(), taken, problems)) {
            taken << tool.name;
            tools.push_back(std::move(tool));
        }
    }
    return tools;
}

} // namespace assistant

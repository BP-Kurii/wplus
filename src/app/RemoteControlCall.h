#pragma once

// The arguments and the answer of one command line command (RemoteControl's handlers);
// shared by RemoteControl.cpp and RemoteControlTools.cpp.
#include "RemoteControl.h"

#include <QDir>
#include <QFileInfo>
#include <QJsonObject>

#include <functional>
#include <memory>

namespace wplus {

struct RemoteControl::Call
{
    QString command;
    QJsonObject args;
    QString cwd;
    QString error;
    bool refused = false;

    bool has(const char *name) const { return args.contains(QLatin1String(name)); }
    QString string(const char *name) const { return args.value(QLatin1String(name)).toString(); }
    qint64 integer(const char *name) const { return qint64(args.value(QLatin1String(name)).toDouble()); }
    bool flag(const char *name) const { return args.value(QLatin1String(name)).toBool(); }
    QString path(const char *name) const
    {
        const QString given = string(name);
        return given.isEmpty() ? given : QFileInfo(QDir(cwd.isEmpty() ? QDir::currentPath() : cwd), given).absoluteFilePath();
    }
    QJsonObject fail(const QString &text)
    {
        error = text;
        return {};
    }

    // An answer that comes later (the structure tree, the spell checker): the handler returns at
    // once, `finish` answers exactly once (a result, or an error).
    using Finish = std::function<void(const QJsonObject &result, const QString &error)>;
    Finish defer()
    {
        deferred = true;
        auto answered = std::make_shared<bool>(false);
        return [reply = this->reply, answered](const QJsonObject &result, const QString &error) {
            if (*answered)
                return;
            *answered = true;
            reply(error.isEmpty() ? QJsonObject{{QStringLiteral("ok"), true}, {QStringLiteral("result"), result}}
                                  : QJsonObject{{QStringLiteral("ok"), false}, {QStringLiteral("error"), error}});
        };
    }
    std::function<void(const QJsonObject &)> reply;
    std::function<bool()> alive; // whether the command line still waits
    bool deferred = false;
    // An event before the answer (watch): {"event": name, ...}.
    void event(const QJsonObject &data) const { reply(data); }
};

} // namespace wplus

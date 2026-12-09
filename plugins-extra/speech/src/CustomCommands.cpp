#include "CustomCommands.h"

#include "Dictation.h"
#include "VoiceCommands.h"

#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>

namespace speech {

namespace {

const QRegularExpression &placeholderPattern()
{
    static const QRegularExpression pattern(QStringLiteral("\\{([^{}\\s]+)\\}"));
    return pattern;
}

// "say", "do": a string or an array of strings.
QStringList strings(const QJsonValue &value)
{
    QStringList list;
    if (value.isString()) {
        list << value.toString();
    } else if (value.isArray()) {
        for (const QJsonValue &item : value.toArray())
            if (item.isString())
                list << item.toString();
    }
    list.removeIf([](const QString &s) { return s.trimmed().isEmpty(); });
    return list;
}

// Quotes and punctuation around a value ("„Error“." -> "Error").
QString trimmedValue(QString text)
{
    static const QString marks = QString::fromUtf8("\"'„“”‚‘’«».,;:!?");
    text = text.trimmed();
    while (!text.isEmpty() && marks.contains(text.front()))
        text.remove(0, 1);
    while (!text.isEmpty() && marks.contains(text.back()))
        text.chop(1);
    return text.trimmed();
}

// The phrase as a pattern: its words in order with anything that is no letter or digit between
// them, each placeholder one or more words.
QRegularExpression phrasePattern(const QString &phrase, QStringList *names)
{
    const QString gap = QStringLiteral("[^\\p{L}\\p{N}]+");
    QStringList parts;
    qsizetype at = 0;
    const auto literal = [&](const QString &text) {
        const QString words = Dictation::simplified(text);
        if (!words.isEmpty())
            for (const QString &word : words.split(QLatin1Char(' ')))
                parts << QRegularExpression::escape(word);
    };
    auto it = placeholderPattern().globalMatch(phrase);
    while (it.hasNext()) {
        const QRegularExpressionMatch m = it.next();
        literal(phrase.mid(at, m.capturedStart() - at));
        parts << QStringLiteral("(.+?)");
        *names << m.captured(1);
        at = m.capturedEnd();
    }
    literal(phrase.mid(at));
    return QRegularExpression(QStringLiteral("^[^\\p{L}\\p{N}]*") + parts.join(gap) + QStringLiteral("[^\\p{L}\\p{N}]*$"),
                              QRegularExpression::CaseInsensitiveOption | QRegularExpression::UseUnicodePropertiesOption);
}

bool fitsLanguage(const CustomCommand &command, const QString &language)
{
    if (command.language.isEmpty() || language.isEmpty() || language == QLatin1String("auto"))
        return true;
    return language.startsWith(command.language, Qt::CaseInsensitive);
}

} // namespace

QStringList CustomCommands::placeholders(const QString &phrase)
{
    QStringList names;
    auto it = placeholderPattern().globalMatch(phrase);
    while (it.hasNext())
        names << it.next().captured(1);
    return names;
}

QString CustomCommands::fillIn(QString text, const QMap<QString, QString> &values)
{
    for (auto it = values.begin(); it != values.end(); ++it)
        text.replace(QLatin1Char('{') + it.key() + QLatin1Char('}'), it.value());
    return text;
}

std::vector<CustomCommand> CustomCommands::parse(const QByteArray &json, const QString &file, QStringList *problems)
{
    std::vector<CustomCommand> commands;
    const auto problem = [&](const QString &what) {
        if (problems)
            *problems << QStringLiteral("%1: %2").arg(file, what);
    };
    QJsonParseError error;
    const QJsonDocument document = QJsonDocument::fromJson(json, &error);
    if (error.error != QJsonParseError::NoError) {
        problem(QStringLiteral("not valid JSON at %1: %2").arg(error.offset).arg(error.errorString()));
        return commands;
    }
    QJsonArray list;
    if (document.isArray())
        list = document.array();
    else if (document.object().contains(QLatin1String("commands")))
        list = document.object().value(QLatin1String("commands")).toArray();
    else if (document.isObject())
        list.append(document.object());
    static const QStringList known{QStringLiteral("say"),  QStringLiteral("command"),   QStringLiteral("do"),
                                   QStringLiteral("insert"), QStringLiteral("dictation"), QStringLiteral("language"),
                                   QStringLiteral("description")};
    for (qsizetype i = 0; i < list.size(); ++i) {
        const QJsonObject object = list.at(i).toObject();
        CustomCommand command;
        command.file = file;
        command.phrases = strings(object.value(QLatin1String("say")));
        const QString where = command.phrases.isEmpty() ? QStringLiteral("command %1").arg(i + 1)
                                                        : QStringLiteral("\"%1\"").arg(command.phrases.first());
        if (command.phrases.isEmpty()) {
            problem(QStringLiteral("%1 has no \"say\"").arg(where));
            continue;
        }
        bool bad = false;
        for (auto it = object.begin(); it != object.end(); ++it) {
            if (!known.contains(it.key())) {
                problem(QStringLiteral("%1: unknown key \"%2\"").arg(where, it.key()));
                bad = true;
            }
        }
        const bool hasCommand = object.contains(QLatin1String("command"));
        const bool hasSteps = object.contains(QLatin1String("do"));
        const bool hasInsert = object.contains(QLatin1String("insert"));
        if (int(hasCommand) + int(hasSteps) + int(hasInsert) != 1) {
            problem(QStringLiteral("%1 needs exactly one of \"command\", \"do\" and \"insert\"").arg(where));
            continue;
        }
        QStringList used; // the placeholders the action uses
        if (hasCommand) {
            command.action = CustomCommand::Action::Command;
            command.command = object.value(QLatin1String("command")).toString().trimmed();
            used = placeholders(command.command);
            if (command.command.isEmpty()) {
                problem(QStringLiteral("%1: \"command\" is empty").arg(where));
                bad = true;
            }
        } else if (hasSteps) {
            command.action = CustomCommand::Action::Steps;
            command.steps = strings(object.value(QLatin1String("do")));
            for (const QString &step : command.steps)
                used += placeholders(step);
            if (command.steps.isEmpty()) {
                problem(QStringLiteral("%1: \"do\" is empty").arg(where));
                bad = true;
            }
        } else {
            command.action = CustomCommand::Action::Insert;
            command.text = object.value(QLatin1String("insert")).toString();
            used = placeholders(command.text);
            if (command.text.isEmpty()) {
                problem(QStringLiteral("%1: \"insert\" is empty").arg(where));
                bad = true;
            }
        }
        // Every phrase must give what the action uses.
        for (const QString &phrase : command.phrases) {
            const QStringList given = placeholders(phrase);
            for (const QString &name : used) {
                if (!given.contains(name)) {
                    problem(QStringLiteral("\"%1\" has no {%2}").arg(phrase, name));
                    bad = true;
                }
            }
            if (Dictation::simplified(QString(phrase).remove(placeholderPattern())).isEmpty()) {
                problem(QStringLiteral("\"%1\" has no words of its own").arg(phrase));
                bad = true;
            }
        }
        command.dictation = object.value(QLatin1String("dictation")).toBool(false);
        if (command.dictation && command.action == CustomCommand::Action::Steps) {
            problem(QStringLiteral("%1: \"dictation\" is for \"insert\" and \"command\" only").arg(where));
            bad = true;
        }
        command.language = object.value(QLatin1String("language")).toString().trimmed().toLower();
        if (!bad)
            commands.push_back(std::move(command));
    }
    return commands;
}

QString CustomCommands::folder(const QString &dataDirectory)
{
    return dataDirectory + QStringLiteral("/speech/commands");
}

std::vector<CustomCommand> CustomCommands::load(const QString &folder, QStringList *problems)
{
    std::vector<CustomCommand> commands;
    const QDir dir(folder);
    if (folder.isEmpty() || !dir.exists())
        return commands;
    for (const QString &name : dir.entryList({QStringLiteral("*.json")}, QDir::Files, QDir::Name)) {
        QFile file(dir.filePath(name));
        if (file.size() > 1024 * 1024 || !file.open(QIODevice::ReadOnly)) {
            if (problems)
                *problems << QStringLiteral("%1: cannot be read (or larger than 1 MB)").arg(name);
            continue;
        }
        for (CustomCommand &command : parse(file.readAll(), name, problems))
            commands.push_back(std::move(command));
    }
    return commands;
}

CustomMatch CustomCommands::match(const QString &spoken, const std::vector<CustomCommand> &commands, const QString &language,
                                  bool plugins)
{
    CustomMatch result;
    const QString said = spoken.trimmed();
    if (Dictation::simplified(said).isEmpty())
        return result;
    const auto candidates = [&](auto &&visit) {
        for (const CustomCommand &command : commands) {
            if ((command.action == CustomCommand::Action::Plugin) != plugins || !fitsLanguage(command, language))
                continue;
            for (const QString &phrase : command.phrases)
                if (visit(command, phrase))
                    return true;
        }
        return false;
    };
    // As written.
    if (candidates([&](const CustomCommand &command, const QString &phrase) {
            QStringList names;
            const QRegularExpressionMatch m = phrasePattern(phrase, &names).match(said);
            if (!m.hasMatch())
                return false;
            QMap<QString, QString> values;
            for (qsizetype i = 0; i < names.size(); ++i) {
                const QString value = trimmedValue(m.captured(int(i) + 1));
                if (value.isEmpty())
                    return false;
                values.insert(names[i], value);
            }
            result.command = &command;
            result.values = values;
            return true;
        }))
        return result;
    // Close: a phrase without placeholders, a word misheard ("Feierabent").
    const QString plain = Dictation::simplified(said);
    const CustomCommand *best = nullptr;
    double bestScore = 0.0;
    candidates([&](const CustomCommand &command, const QString &phrase) {
        if (!placeholders(phrase).isEmpty())
            return false;
        const QString words = Dictation::simplified(phrase);
        if (words.size() < 6)
            return false;
        const double score = VoiceCommands::similarity(words, plain);
        if (score > bestScore) {
            bestScore = score;
            best = &command;
        }
        return false;
    });
    if (best && bestScore >= 0.85)
        result.command = best;
    return result;
}

} // namespace speech

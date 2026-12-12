#include "SettingsProfiles.h"

#include "AppSettings.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSaveFile>

namespace wplus {

namespace {

// The annotations: who may reach a settings key from outside. The first matching rule
// wins; keys without a rule are Full. Patterns: '*' for any text, case ignored.
struct Rule
{
    const char *pattern;
    SettingAccess access;
    const char *reason;
};
const Rule kRules[] = {
    // Remote control must never switch itself on or off, nor its masking of passwords.
    {"remote/*", SettingAccess::ReadOnly, "remote control and its masking"},
    {"api/secretStorage", SettingAccess::ReadOnly, "where API secrets are kept"},
    {"network/asked", SettingAccess::ReadOnly, "the first start's question"},
    {"associations/offered", SettingAccess::ReadOnly, "the first start's question"},
    // Protections against files from elsewhere: only the user switches them off.
    {"git/protect", SettingAccess::ReadOnly, "git in repositories whose configuration starts programs"},
    {"schema/hosts", SettingAccess::ReadOnly, "servers schemas are downloaded from without asking"},
    // Secret values never belong in the settings (SecretStore); should one ever arrive, it stays hidden.
    {"*password*", SettingAccess::Hidden, "a secret"},
    {"*passwd*", SettingAccess::Hidden, "a secret"},
    {"*secret*", SettingAccess::Hidden, "a secret"},
    {"*token*", SettingAccess::Hidden, "a secret"},
    {"*apikey*", SettingAccess::Hidden, "a secret"},
    {"*api_key*", SettingAccess::Hidden, "a secret"},
    {"*credential*", SettingAccess::Hidden, "a secret"},
    {"*privatekey*", SettingAccess::Hidden, "a secret"},
};

// Keys the settings file leaves out while they are empty.
const QStringList kOptionalKeys{QStringLiteral("shortcuts/custom"), QStringLiteral("projects/strongMarkers"),
                                QStringLiteral("projects/weakMarkers")};

QVariant jsonToVariant(const QJsonValue &value)
{
    if (value.isArray()) {
        QStringList list;
        for (const QJsonValue &item : value.toArray())
            list << item.toVariant().toString();
        return list;
    }
    return value.toVariant();
}

QJsonValue variantToJson(const QVariant &value)
{
    if (value.typeId() == QMetaType::QStringList)
        return QJsonArray::fromStringList(value.toStringList());
    return QJsonValue::fromVariant(value);
}

} // namespace

SettingsProfiles::SettingsProfiles(AppSettings *settings)
    : m_settings(settings)
{
}

SettingAccess SettingsProfiles::access(const QString &key)
{
    for (const Rule &rule : kRules) {
        // '*' also across '/' (no path rules).
        const QRegularExpression pattern(
            QRegularExpression::wildcardToRegularExpression(QLatin1String(rule.pattern), QRegularExpression::NonPathWildcardConversion),
            QRegularExpression::CaseInsensitiveOption);
        if (pattern.match(key).hasMatch())
            return rule.access;
    }
    return SettingAccess::Full;
}

QString SettingsProfiles::accessName(SettingAccess access)
{
    switch (access) {
    case SettingAccess::Full:
        return QStringLiteral("full");
    case SettingAccess::ReadOnly:
        return QStringLiteral("read-only");
    case SettingAccess::Hidden:
        return QStringLiteral("hidden");
    }
    return {};
}

static QVariantMap withoutHidden(QVariantMap map)
{
    for (auto it = map.begin(); it != map.end();)
        it = SettingsProfiles::access(it.key()) == SettingAccess::Hidden ? map.erase(it) : std::next(it);
    return map;
}

QVariantMap SettingsProfiles::current() const
{
    return withoutHidden(m_settings->toMap(m_settings->values()));
}

QVariantMap SettingsProfiles::defaults() const
{
    return withoutHidden(m_settings->toMap(AppSettingsValues()));
}

QVariantMap SettingsProfiles::changeable() const
{
    QVariantMap map = current();
    for (auto it = map.begin(); it != map.end();)
        it = access(it.key()) == SettingAccess::Full ? std::next(it) : map.erase(it);
    return map;
}

bool SettingsProfiles::isKey(const QString &key) const
{
    return isKeyOf(key, current(), defaults());
}

bool SettingsProfiles::isKeyOf(const QString &key, const QVariantMap &current, const QVariantMap &defaults)
{
    if (current.contains(key) || defaults.contains(key) || kOptionalKeys.contains(key))
        return true;
    // A document type's override: documentTypes/<type>/<key>.
    const QStringList parts = key.split(QLatin1Char('/'));
    return parts.size() == 3 && parts[0] == QLatin1String("documentTypes") && !parts[1].isEmpty()
        && AppSettings::documentTypeKeys().contains(parts[2]);
}

QVariant SettingsProfiles::parseValue(const QVariant &current, const QString &text)
{
    const QString trimmed = text.trimmed();
    switch (current.typeId()) {
    case QMetaType::Bool: {
        static const QStringList yes{QStringLiteral("true"), QStringLiteral("on"), QStringLiteral("yes"), QStringLiteral("1")};
        static const QStringList no{QStringLiteral("false"), QStringLiteral("off"), QStringLiteral("no"), QStringLiteral("0")};
        if (yes.contains(trimmed.toLower()))
            return true;
        if (no.contains(trimmed.toLower()))
            return false;
        return {};
    }
    case QMetaType::Int:
    case QMetaType::LongLong: {
        bool ok = false;
        const qlonglong number = trimmed.toLongLong(&ok);
        return ok ? QVariant(number) : QVariant();
    }
    case QMetaType::Double: {
        bool ok = false;
        const double number = trimmed.toDouble(&ok);
        return ok ? QVariant(number) : QVariant();
    }
    case QMetaType::QStringList: {
        if (trimmed.startsWith(QLatin1Char('['))) {
            const QJsonDocument json = QJsonDocument::fromJson(trimmed.toUtf8());
            return json.isArray() ? jsonToVariant(json.array()) : QVariant();
        }
        return trimmed.isEmpty() ? QStringList() : QStringList{text};
    }
    default:
        return text;
    }
}

bool SettingsProfiles::change(const QVariantMap &changes, const QStringList &resets, bool temporary, QString *error,
                              QVariantMap *applied)
{
    const auto fail = [error](const QString &text) {
        if (error)
            *error = text;
        return false;
    };
    QStringList keys = changes.keys() + resets;
    const QVariantMap known = current();
    const QVariantMap defaultValues = defaults();
    for (const QString &key : keys) {
        const SettingAccess rule = access(key);
        if (rule == SettingAccess::Hidden || !isKeyOf(key, known, defaultValues))
            return fail(QStringLiteral("There is no setting \"%1\" (see \"wplus settings get\").").arg(key));
        if (rule == SettingAccess::ReadOnly)
            return fail(QStringLiteral("\"%1\" can only be changed in w+ (Preferences), not from outside.").arg(key));
    }
    if (temporary && !hasTemporaryChanges() && !createPoint(temporaryPoint(), true, error))
        return false;
    m_settings->setValues(m_settings->fromMap(m_settings->values(), changes, resets));
    if (applied) {
        const QVariantMap now = current();
        applied->clear();
        for (const QString &key : keys)
            applied->insert(key, now.value(key));
    }
    return true;
}

// --- files

bool SettingsProfiles::isValidName(const QString &name)
{
    static const QRegularExpression pattern(QStringLiteral("^[A-Za-z0-9 ._-]{1,64}$"));
    return pattern.match(name).hasMatch() && !name.startsWith(QLatin1Char('.')) && name.trimmed() == name;
}

QString SettingsProfiles::profilesDirectory() const
{
    return QDir(m_settings->dataDirectory()).filePath(QStringLiteral("profiles"));
}

QString SettingsProfiles::pointsDirectory() const
{
    return QDir(m_settings->dataDirectory()).filePath(QStringLiteral("restore-points"));
}

QVariantMap SettingsProfiles::readFile(const QString &path, QString *error) const
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        if (error)
            *error = QStringLiteral("\"%1\" does not exist.").arg(QFileInfo(path).completeBaseName());
        return {};
    }
    QJsonParseError parseError;
    const QJsonDocument json = QJsonDocument::fromJson(file.readAll(), &parseError);
    const QJsonObject settings = json.object().value(QStringLiteral("settings")).toObject();
    if (parseError.error != QJsonParseError::NoError || settings.isEmpty()) {
        if (error)
            *error = QStringLiteral("\"%1\" is not a settings file of w+.").arg(QDir::toNativeSeparators(path));
        return {};
    }
    QVariantMap values;
    for (auto it = settings.begin(); it != settings.end(); ++it)
        values.insert(it.key(), jsonToVariant(it.value()));
    return values;
}

bool SettingsProfiles::writeFile(const QString &path, const QVariantMap &values, QString *error) const
{
    QJsonObject settings;
    for (auto it = values.cbegin(); it != values.cend(); ++it)
        settings.insert(it.key(), variantToJson(it.value()));
    const QJsonObject root{{QStringLiteral("created"), QDateTime::currentDateTime().toString(Qt::ISODate)},
                           {QStringLiteral("settings"), settings}};
    QDir().mkpath(QFileInfo(path).absolutePath());
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(QJsonDocument(root).toJson()) < 0 || !file.commit()) {
        if (error)
            *error = QStringLiteral("Could not write %1: %2").arg(QDir::toNativeSeparators(path), file.errorString());
        return false;
    }
    return true;
}

// --- profiles

QStringList SettingsProfiles::profiles() const
{
    QStringList names;
    for (const QFileInfo &file : QDir(profilesDirectory()).entryInfoList({QStringLiteral("*.json")}, QDir::Files, QDir::Name))
        names << file.completeBaseName();
    return names;
}

bool SettingsProfiles::saveProfile(const QString &name, const QStringList &prefixes, bool overwrite, QString *error)
{
    if (!isValidName(name)) {
        if (error)
            *error = QStringLiteral("\"%1\" is no profile name: letters, digits, space, '.', '_', '-' (at most 64).").arg(name);
        return false;
    }
    const QString path = QDir(profilesDirectory()).filePath(name + QStringLiteral(".json"));
    if (!overwrite && QFile::exists(path)) {
        if (error)
            *error = QStringLiteral("The profile \"%1\" exists (--overwrite replaces it).").arg(name);
        return false;
    }
    QVariantMap values = changeable();
    if (!prefixes.isEmpty()) {
        for (auto it = values.begin(); it != values.end();) {
            const QString &key = it.key();
            const bool wanted = std::any_of(prefixes.begin(), prefixes.end(), [&key](const QString &prefix) {
                return key == prefix || key.startsWith(prefix.endsWith(QLatin1Char('/')) ? prefix : prefix + QLatin1Char('/'));
            });
            it = wanted ? std::next(it) : values.erase(it);
        }
        if (values.isEmpty()) {
            if (error)
                *error = QStringLiteral("No setting starts with %1.").arg(prefixes.join(QStringLiteral(", ")));
            return false;
        }
    }
    return writeFile(path, values, error);
}

std::optional<QVariantMap> SettingsProfiles::profile(const QString &name, QString *error) const
{
    if (!isValidName(name)) {
        if (error)
            *error = QStringLiteral("There is no profile \"%1\".").arg(name);
        return std::nullopt;
    }
    QString readError;
    const QVariantMap values = readFile(QDir(profilesDirectory()).filePath(name + QStringLiteral(".json")), &readError);
    if (values.isEmpty()) {
        if (error)
            *error = QStringLiteral("There is no profile \"%1\" (%2).").arg(name, readError);
        return std::nullopt;
    }
    return values;
}

bool SettingsProfiles::loadProfile(const QString &name, bool temporary, QString *error, QVariantMap *applied)
{
    const std::optional<QVariantMap> values = profile(name, error);
    if (!values)
        return false;
    // Only what may be changed from outside: a profile edited by hand never reaches protected keys.
    QVariantMap changes;
    const QVariantMap known = current();
    const QVariantMap defaultValues = defaults();
    for (auto it = values->cbegin(); it != values->cend(); ++it)
        if (access(it.key()) == SettingAccess::Full && isKeyOf(it.key(), known, defaultValues))
            changes.insert(it.key(), it.value());
    return change(changes, {}, temporary, error, applied);
}

bool SettingsProfiles::deleteProfile(const QString &name, QString *error)
{
    const QString path = QDir(profilesDirectory()).filePath(name + QStringLiteral(".json"));
    if (!isValidName(name) || !QFile::exists(path)) {
        if (error)
            *error = QStringLiteral("There is no profile \"%1\".").arg(name);
        return false;
    }
    return QFile::remove(path);
}

// --- restore points

QString SettingsProfiles::temporaryPoint()
{
    return QStringLiteral("temporary");
}

QList<SettingsProfiles::Point> SettingsProfiles::points() const
{
    QList<Point> list;
    for (const QFileInfo &file : QDir(pointsDirectory()).entryInfoList({QStringLiteral("*.json")}, QDir::Files, QDir::Time)) {
        QFile reader(file.filePath());
        if (!reader.open(QIODevice::ReadOnly))
            continue;
        const QJsonObject root = QJsonDocument::fromJson(reader.readAll()).object();
        list.append({file.completeBaseName(), QDateTime::fromString(root.value(QStringLiteral("created")).toString(), Qt::ISODate),
                     int(root.value(QStringLiteral("settings")).toObject().size())});
    }
    return list;
}

bool SettingsProfiles::createPoint(const QString &name, bool overwrite, QString *error)
{
    if (!isValidName(name)) {
        if (error)
            *error = QStringLiteral("\"%1\" is no name for a restore point: letters, digits, space, '.', '_', '-'.").arg(name);
        return false;
    }
    const QString path = QDir(pointsDirectory()).filePath(name + QStringLiteral(".json"));
    if (!overwrite && QFile::exists(path)) {
        if (error)
            *error = QStringLiteral("The restore point \"%1\" exists.").arg(name);
        return false;
    }
    return writeFile(path, changeable(), error);
}

bool SettingsProfiles::applyPoint(const QString &name, QString *error)
{
    const QString path = QDir(pointsDirectory()).filePath(name + QStringLiteral(".json"));
    QString readError;
    const QVariantMap values = isValidName(name) ? readFile(path, &readError) : QVariantMap();
    if (values.isEmpty()) {
        if (error)
            *error = QStringLiteral("There is no restore point \"%1\".").arg(name);
        return false;
    }
    // Every changeable key back to the point's value; keys the point does not know: defaults.
    QVariantMap changes;
    QStringList resets;
    const QVariantMap known = current();
    const QVariantMap defaultValues = defaults();
    for (auto it = values.cbegin(); it != values.cend(); ++it)
        if (access(it.key()) == SettingAccess::Full && isKeyOf(it.key(), known, defaultValues))
            changes.insert(it.key(), it.value());
    for (const QString &key : changeable().keys())
        if (!values.contains(key))
            resets << key;
    m_settings->setValues(m_settings->fromMap(m_settings->values(), changes, resets));
    if (name == temporaryPoint())
        QFile::remove(path);
    return true;
}

bool SettingsProfiles::deletePoint(const QString &name, QString *error)
{
    const QString path = QDir(pointsDirectory()).filePath(name + QStringLiteral(".json"));
    if (!isValidName(name) || !QFile::exists(path)) {
        if (error)
            *error = QStringLiteral("There is no restore point \"%1\".").arg(name);
        return false;
    }
    return QFile::remove(path);
}

bool SettingsProfiles::hasTemporaryChanges() const
{
    return QFile::exists(QDir(pointsDirectory()).filePath(temporaryPoint() + QStringLiteral(".json")));
}

bool SettingsProfiles::endTemporary(bool restore, QString *error)
{
    if (!hasTemporaryChanges())
        return true;
    if (restore)
        return applyPoint(temporaryPoint(), error);
    return deletePoint(temporaryPoint(), error);
}

} // namespace wplus

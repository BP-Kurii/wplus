#pragma once

#include <QDateTime>
#include <QList>
#include <QString>
#include <QStringList>
#include <QVariantMap>

#include <optional>

namespace wplus {

class AppSettings;

// Who may see and change a setting key from outside the preferences: the command line
// and profiles. Secrets never live in the settings (SecretStore); this keeps them out should one
// ever be added, and keeps remote control from switching itself on or off.
enum class SettingAccess {
    Full,     // read and changed by the command line, kept in profiles and restore points
    ReadOnly, // read, never changed from outside (only in the preferences)
    Hidden,   // neither read nor changed from outside
};

// The settings as keys for the command line, settings profiles (<data>/profiles/<name>.json) and
// restore points (<data>/restore-points/<name>.json). A temporary change makes the restore point
// "temporary" first; it is applied again when w+ ends (or at the next start after a crash), unless
// the changes are kept.
class SettingsProfiles
{
public:
    explicit SettingsProfiles(AppSettings *settings);

    // The rule of a key: the table in SettingsProfiles.cpp ("annotations" by key or pattern).
    static SettingAccess access(const QString &key);
    static QString accessName(SettingAccess access); // "full", "read-only", "hidden"

    // The current settings and the defaults, without hidden keys.
    QVariantMap current() const;
    QVariantMap defaults() const;
    // Whether `key` names a setting (also a document type's override that is not set now).
    bool isKey(const QString &key) const;

    // Changes settings (`resets`: back to their defaults). Refuses unknown, read-only and hidden
    // keys and changes nothing then. `applied`: the values as they are now (corrected like in the
    // settings file, e.g. limits). `temporary`: the restore point "temporary" first.
    bool change(const QVariantMap &changes, const QStringList &resets, bool temporary, QString *error,
                QVariantMap *applied = nullptr);
    // A text from the command line as the type of the key's current value (true/false, numbers,
    // JSON arrays for lists).
    static QVariant parseValue(const QVariant &current, const QString &text);

    // --- profiles
    QStringList profiles() const;
    // The settings (only keys starting with one of `prefixes`, all if empty) as a profile.
    bool saveProfile(const QString &name, const QStringList &prefixes, bool overwrite, QString *error);
    std::optional<QVariantMap> profile(const QString &name, QString *error) const;
    bool loadProfile(const QString &name, bool temporary, QString *error, QVariantMap *applied = nullptr);
    bool deleteProfile(const QString &name, QString *error);

    // --- restore points
    struct Point
    {
        QString name;
        QDateTime created;
        int count = 0;
    };
    static QString temporaryPoint(); // "temporary"
    QList<Point> points() const;
    bool createPoint(const QString &name, bool overwrite, QString *error);
    // The settings of the point again; it stays unless it is the temporary one.
    bool applyPoint(const QString &name, QString *error);
    bool deletePoint(const QString &name, QString *error);
    bool hasTemporaryChanges() const;
    // Temporary changes end: undone (restore) or kept; the temporary point goes either way.
    bool endTemporary(bool restore, QString *error = nullptr);

    QString profilesDirectory() const;
    QString pointsDirectory() const;
    // Names of profiles and points: letters, digits, space, '.', '_', '-'; at most 64 characters.
    static bool isValidName(const QString &name);

private:
    QVariantMap readFile(const QString &path, QString *error) const;
    bool writeFile(const QString &path, const QVariantMap &values, QString *error) const;
    QVariantMap changeable() const; // current(), only Full keys
    static bool isKeyOf(const QString &key, const QVariantMap &current, const QVariantMap &defaults);

    AppSettings *m_settings;
};

} // namespace wplus

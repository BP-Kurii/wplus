#pragma once

#include <wplus/PluginApi.h>

#include <QHash>
#include <QJsonObject>
#include <QObject>
#include <QRegularExpression>
#include <QStringList>

#include <memory>
#include <vector>

namespace wplus::binary {

// A game's profile for a described format, from <data>/binary-formats/profiles/
// <format id>/*.json: names for its parts and structures of its own. GVAS is used by thousands
// of Unreal Engine games, each with its own properties and structs.
//   {"name": "Delta Zone", "match": {"saveGameClass": "/Script/DeltaZone.*"},
//    "labels": {"Ammo": "Munition", "PlayerStats.Health": "Gesundheit"},
//    "structs": {"ItemSlot": [{"field": "ItemId", "type": "i32"}, {"field": "Count", "type": "i32"}]}}
struct FormatProfile
{
    QString name;
    QString file;                                              // where it was read from
    std::vector<std::pair<QString, QRegularExpression>> match; // id -> wildcard of its value
    QHash<QString, QString> labels;                            // key path or key -> name
    QJsonObject tables;                                        // other objects, e.g. "structs"
    QJsonObject json;                                          // the whole file, for changing it
};

// JPEG with its segments and EXIF (TIFF IFDs, values, thumbnail).
class JpegFormat : public BinaryFormat
{
public:
    QString formatId() const override { return QStringLiteral("jpeg"); }
    QString formatName() const override { return QStringLiteral("JPEG"); }
    int detect(const QString &fileName, QByteArrayView head) const override;
    BinaryStructure analyze(qint64 size, const std::function<QByteArray(qint64, qint64)> &read,
                            const std::atomic_bool &cancelled) const override;
};

// Windows executables and libraries (PE/COFF: EXE, DLL, SYS, ...).
class PeFormat : public BinaryFormat
{
public:
    QString formatId() const override { return QStringLiteral("pe"); }
    QString formatName() const override { return QStringLiteral("EXE/DLL (PE)"); }
    int detect(const QString &fileName, QByteArrayView head) const override;
    BinaryStructure analyze(qint64 size, const std::function<QByteArray(qint64, qint64)> &read,
                            const std::atomic_bool &cancelled) const override;
};

// A format from a description file (JSON): read at run time, so new formats need
// no build. See resources/binary-formats/README.md for the language.
// It splits large files piece by piece and edits text fields with the sizes around them
// (BinaryWindows, BinaryTextEditing).
class DescribedFormat : public BinaryFormat, public BinaryWindows, public BinaryTextEditing
{
public:
    // nullptr and `error` if the description is not valid.
    static std::unique_ptr<DescribedFormat> fromJson(const QByteArray &json, QString *error = nullptr);

    QString formatId() const override { return m_id; }
    QString formatName() const override { return m_name; }
    QString source() const { return m_source; }
    void setSource(const QString &source) { m_source = source; }
    QStringList extensions() const { return m_extensions; }
    int detect(const QString &fileName, QByteArrayView head) const override;
    BinaryStructure analyze(qint64 size, const std::function<QByteArray(qint64, qint64)> &read,
                            const std::atomic_bool &cancelled) const override;
    BinaryWindow analyzeFrom(qint64 size, const std::function<QByteArray(qint64, qint64)> &read,
                             const std::atomic_bool &cancelled, qint64 from) const override;
    bool canEditText(const QString &fieldType) const override;
    bool textChanges(qint64 size, const std::function<QByteArray(qint64, qint64)> &read, const std::atomic_bool &cancelled,
                     qint64 fieldStart, qint64 fieldEnd, const QString &text, std::vector<BinaryChange> *changes,
                     QString *error) const override;
    void *extension(QByteArrayView name) override;

    // Game profiles: parsed from JSON (nullopt and `error` if it is no profile).
    static std::optional<FormatProfile> profileFromJson(const QByteArray &json, QString *error);
    void setProfiles(std::vector<FormatProfile> profiles);
    const std::vector<FormatProfile> &profiles() const { return *m_profiles; }
    // The ids that tell games apart ("profileMatch" of the description); empty: no profiles.
    QStringList profileIds() const;
    // What a profile could call the part at `offset`: the innermost section with "labelBy".
    struct PartName
    {
        QString path;  // "PlayerStats.Ammo"
        QString key;   // "Ammo"
        QString label; // its name now ("" if none)
        const FormatProfile *profile = nullptr; // the file's profile, if one fits
        QMap<QString, QString> ids; // the values of profileIds() in this file
    };
    std::optional<PartName> partNameAt(qint64 size, const std::function<QByteArray(qint64, qint64)> &read,
                                       const std::atomic_bool &cancelled, qint64 offset) const;

private:
    struct Magic
    {
        qint64 offset = 0;
        qint64 within = 0;                   // > 0: anywhere in that many bytes from offset
        std::vector<QByteArray> alternatives; // one of them must be there
    };
    QString m_id;
    QString m_name;
    QString m_source;
    QStringList m_extensions;
    std::vector<Magic> m_magic;
    bool m_bigEndian = false;
    QJsonObject m_description;
    std::shared_ptr<const std::vector<FormatProfile>> m_profiles = std::make_shared<const std::vector<FormatProfile>>();
};

// Registers the binary formats: the built-in ones (JPEG, PE) and every description
// (built-in BMP, PNG, MP3, ZIP, WAV, GIF, and the user's own in the "binary-formats" folder).
class BinaryFormatsPlugin : public QObject, public Plugin, public ContextMenuProvider
{
    Q_OBJECT
    Q_INTERFACES(wplus::Plugin)

public:
    BinaryFormatsPlugin();
    ~BinaryFormatsPlugin() override;
    QString id() const override { return QStringLiteral("org.wplus.binaryformats"); }
    QString name() const override;
    QString description() const override;
    void initialize(PluginHost &host) override;
    void shutdown() override;
    // Preferences > Plugins > Binary Formats: which formats are used.
    PluginSettingsPage *createSettingsPage(QWidget *parent) override;
    void setDisabled(const QStringList &ids); // kept in the settings; registers the others again
    QStringList disabled() const { return m_disabled; }

    // The folder of the user's own format descriptions.
    QString userFolder() const; // <data>/binary-formats (the host's data folder)
    // Reads the descriptions (built-in, then the folder; a file with the same id replaces
    // an earlier one). Errors are collected as "file: message".
    static std::vector<std::unique_ptr<DescribedFormat>> loadDescriptions(const QString &folder, QStringList *errors);
    // Game profiles: <folder>/profiles/<format id>/*.json given to each format.
    static void loadProfiles(const std::vector<std::unique_ptr<DescribedFormat>> &formats, const QString &folder, QStringList *errors);
    // Gives the part at `path`/the profile's file a name ("" removes it): changes the file's
    // profile in <folder>/profiles/<format id>, or makes one for the game. False with `error`.
    static bool saveLabel(const DescribedFormat &format, const DescribedFormat::PartName &part, const QString &label,
                          const QString &folder, QString *error);

    // The hex view's context menu: "Name This Value..." for formats with game profiles.
    void entries(const ContextMenuRequest &request, std::vector<ContextMenuEntry> &entries) override;
    void run(const ContextMenuRequest &request, const QString &id) override;

private:
    void reload();
    // The described format of the active document (the best detected one), or nullptr.
    const DescribedFormat *activeFormat() const;

    void registerFormats(bool add);

    PluginHost *m_host = nullptr;
    JpegFormat m_jpeg;
    PeFormat m_pe;
    std::vector<std::unique_ptr<DescribedFormat>> m_described; // all, also those switched off
    QStringList m_disabled;
};

} // namespace wplus::binary

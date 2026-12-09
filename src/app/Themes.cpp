#include "Themes.h"

#include <QApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSaveFile>
#include <QStyle>

namespace wplus::Themes {

namespace {

const QString kUser = QStringLiteral("user:");

QString fileOf(const QString &dataDirectory, const QString &id)
{
    if (!id.startsWith(kUser))
        return {};
    const QString name = id.mid(kUser.size());
    if (name.isEmpty() || name.contains(QLatin1Char('/')) || name.contains(QLatin1Char('\\')) || name.contains(QStringLiteral("..")))
        return {};
    return folder(dataDirectory) + QLatin1Char('/') + name + QStringLiteral(".json");
}

QJsonObject read(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return {};
    const QJsonDocument document = QJsonDocument::fromJson(file.readAll());
    return document.isObject() ? document.object() : QJsonObject();
}

} // namespace

QPalette windowPalette(bool dark)
{
    if (!dark)
        return QApplication::style()->standardPalette();
    const QColor window(0x2D, 0x2D, 0x30);
    const QColor text(0xE6, 0xE6, 0xE6);
    const QColor disabledText(0x80, 0x80, 0x80);
    QPalette palette(window);
    palette.setColor(QPalette::Window, window);
    palette.setColor(QPalette::WindowText, text);
    palette.setColor(QPalette::Base, QColor(0x1E, 0x1E, 0x1E));
    palette.setColor(QPalette::AlternateBase, QColor(0x26, 0x26, 0x28));
    palette.setColor(QPalette::ToolTipBase, QColor(0x3C, 0x3C, 0x40));
    palette.setColor(QPalette::ToolTipText, text);
    palette.setColor(QPalette::Text, text);
    palette.setColor(QPalette::PlaceholderText, QColor(0x8A, 0x8A, 0x8A));
    palette.setColor(QPalette::Button, QColor(0x37, 0x37, 0x3B));
    palette.setColor(QPalette::ButtonText, text);
    palette.setColor(QPalette::BrightText, QColor(0xFF, 0x6B, 0x6B));
    palette.setColor(QPalette::Light, QColor(0x50, 0x50, 0x55));
    palette.setColor(QPalette::Midlight, QColor(0x42, 0x42, 0x46));
    palette.setColor(QPalette::Mid, QColor(0x25, 0x25, 0x27));
    palette.setColor(QPalette::Dark, QColor(0x1A, 0x1A, 0x1C));
    palette.setColor(QPalette::Shadow, QColor(0x0E, 0x0E, 0x0F));
    palette.setColor(QPalette::Highlight, QColor(0x2F, 0x65, 0xCA));
    palette.setColor(QPalette::HighlightedText, Qt::white);
    palette.setColor(QPalette::Link, QColor(0x4E, 0xA1, 0xFF));
    palette.setColor(QPalette::LinkVisited, QColor(0xB0, 0x8C, 0xFF));
    palette.setColor(QPalette::Accent, QColor(0x2F, 0x65, 0xCA));
    for (const QPalette::ColorRole role : {QPalette::WindowText, QPalette::Text, QPalette::ButtonText, QPalette::HighlightedText})
        palette.setColor(QPalette::Disabled, role, disabledText);
    palette.setColor(QPalette::Disabled, QPalette::Highlight, QColor(0x45, 0x45, 0x4A));
    return palette;
}

QString folder(const QString &dataDirectory)
{
    return dataDirectory + QStringLiteral("/themes");
}

QList<Info> available(const QString &dataDirectory)
{
    QList<Info> themes{{QStringLiteral("system"), QStringLiteral("System"), true},
                       {QStringLiteral("light"), QStringLiteral("Light"), true},
                       {QStringLiteral("dark"), QStringLiteral("Dark"), true}};
    const QDir dir(folder(dataDirectory));
    for (const QFileInfo &file : dir.entryInfoList({QStringLiteral("*.json")}, QDir::Files, QDir::Name | QDir::IgnoreCase)) {
        const QJsonObject theme = read(file.filePath());
        if (theme.isEmpty())
            continue;
        themes.append({kUser + file.completeBaseName(), theme.value(QStringLiteral("name")).toString(file.completeBaseName()), false});
    }
    return themes;
}

Theme load(const QString &dataDirectory, const QString &id, bool systemIsDark)
{
    Theme theme;
    theme.id = id;
    if (id == QLatin1String("dark") || (id == QLatin1String("system") && systemIsDark)) {
        theme.base = QStringLiteral("dark");
        theme.dark = true;
        theme.colors = EditorTheme::dark();
        return theme;
    }
    theme.base = QStringLiteral("light");
    if (!id.startsWith(kUser)) {
        if (id != QLatin1String("light") && id != QLatin1String("system"))
            theme.id = QStringLiteral("light");
        return theme;
    }
    const QJsonObject json = read(fileOf(dataDirectory, id));
    theme.name = json.value(QStringLiteral("name")).toString(id.mid(kUser.size()));
    theme.base = json.value(QStringLiteral("base")).toString() == QLatin1String("dark") ? QStringLiteral("dark") : QStringLiteral("light");
    theme.dark = theme.base == QLatin1String("dark");
    theme.colors = EditorTheme::fromJson(json.value(QStringLiteral("colors")).toObject(),
                                         theme.dark ? EditorTheme::dark() : EditorTheme::light());
    return theme;
}

QString save(const QString &dataDirectory, const QString &id, const QString &name, const QString &base, const EditorTheme &colors)
{
    QString path = fileOf(dataDirectory, id);
    QString newId = id;
    if (path.isEmpty()) {
        // A file name from the theme's name: "My Theme!" -> "My Theme", unique.
        QString stem = QString(name).replace(QRegularExpression(QStringLiteral("[^\\w\\- ]")), QString()).trimmed();
        if (stem.isEmpty())
            stem = QStringLiteral("theme");
        QString candidate = stem;
        for (int n = 2; QFile::exists(folder(dataDirectory) + QLatin1Char('/') + candidate + QStringLiteral(".json")); ++n)
            candidate = stem + QLatin1Char(' ') + QString::number(n);
        newId = kUser + candidate;
        path = fileOf(dataDirectory, newId);
    }
    QDir().mkpath(folder(dataDirectory));
    const bool dark = base == QLatin1String("dark");
    QJsonObject json{{QStringLiteral("name"), name},
                     {QStringLiteral("base"), dark ? QStringLiteral("dark") : QStringLiteral("light")},
                     {QStringLiteral("colors"), colors.toJson(dark ? EditorTheme::dark() : EditorTheme::light())}};
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly))
        return {};
    file.write(QJsonDocument(json).toJson(QJsonDocument::Indented));
    return file.commit() ? newId : QString();
}

bool remove(const QString &dataDirectory, const QString &id)
{
    const QString path = fileOf(dataDirectory, id);
    return !path.isEmpty() && QFile::remove(path);
}

QString import(const QString &dataDirectory, const QString &file)
{
    const QJsonObject json = read(file);
    if (!json.contains(QStringLiteral("colors")))
        return {};
    const QString name = json.value(QStringLiteral("name")).toString(QFileInfo(file).completeBaseName());
    const QString base = json.value(QStringLiteral("base")).toString();
    const EditorTheme colors = EditorTheme::fromJson(json.value(QStringLiteral("colors")).toObject(),
                                                     base == QLatin1String("dark") ? EditorTheme::dark() : EditorTheme::light());
    return save(dataDirectory, {}, name, base, colors);
}

bool exportTo(const QString &dataDirectory, const QString &id, const QString &file)
{
    const Theme theme = load(dataDirectory, id, false);
    QJsonObject json{{QStringLiteral("name"), theme.name.isEmpty() ? id : theme.name},
                     {QStringLiteral("base"), theme.base},
                     {QStringLiteral("colors"), theme.colors.toJson(theme.dark ? EditorTheme::dark() : EditorTheme::light())}};
    QSaveFile out(file);
    if (!out.open(QIODevice::WriteOnly))
        return false;
    out.write(QJsonDocument(json).toJson(QJsonDocument::Indented));
    return out.commit();
}

} // namespace wplus::Themes

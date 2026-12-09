#include "core/ProjectRoot.h"

#include <QFileInfo>
#include <QRegularExpression>

namespace wplus {

namespace {

constexpr int kMaxLevels = 64;

Qt::CaseSensitivity pathCase()
{
#ifdef Q_OS_WIN
    return Qt::CaseInsensitive;
#else
    return Qt::CaseSensitive;
#endif
}

QStringList splitList(const QString &text)
{
    QStringList list;
    for (const QString &part : text.split(QRegularExpression(QStringLiteral("[;,]")), Qt::SkipEmptyParts)) {
        const QString name = part.trimmed();
        if (!name.isEmpty())
            list << name;
    }
    return list;
}

// The first of `markers` that exists in `folder`.
QString firstMarkerIn(const QDir &folder, const QStringList &markers)
{
    QStringList wildcards;
    for (const QString &marker : markers) {
        if (marker.contains(QLatin1Char('*')) || marker.contains(QLatin1Char('?')))
            wildcards << marker;
        else if (QFileInfo::exists(folder.filePath(marker)))
            return marker;
    }
    if (wildcards.isEmpty())
        return {};
    const QStringList found = folder.entryList(wildcards, QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot);
    for (const QString &wildcard : wildcards) {
        const QRegularExpression re(QRegularExpression::wildcardToRegularExpression(wildcard),
                                    pathCase() == Qt::CaseInsensitive ? QRegularExpression::CaseInsensitiveOption
                                                                      : QRegularExpression::NoPatternOption);
        for (const QString &name : found)
            if (re.match(name).hasMatch())
                return wildcard;
    }
    return {};
}

} // namespace

QString folderOf(const QString &path)
{
    if (path.isEmpty())
        return {};
    const QFileInfo info(path);
    return QDir::cleanPath(info.isDir() ? info.absoluteFilePath() : info.absolutePath());
}

bool folderContains(const QString &folder, const QString &path)
{
    if (folder.isEmpty() || path.isEmpty())
        return false;
    // QFileInfo for both: on Windows QDir("/a").absolutePath() stays "/a" while QFileInfo adds the drive.
    const QString a = QDir::cleanPath(QFileInfo(folder).absoluteFilePath());
    const QString b = QDir::cleanPath(QFileInfo(path).absoluteFilePath());
    if (a.compare(b, pathCase()) == 0)
        return true;
    const QString prefix = a.endsWith(QLatin1Char('/')) ? a : a + QLatin1Char('/');
    return b.startsWith(prefix, pathCase());
}

QString walkUpwards(const QString &path, const std::function<bool(const QDir &)> &visit)
{
    const QString start = folderOf(path);
    if (start.isEmpty())
        return {};
    QDir dir(start);
    for (int level = 0; level < kMaxLevels; ++level) {
        if (visit(dir))
            return dir.absolutePath();
        if (!dir.cdUp())
            break;
    }
    return {};
}

QString ProjectMarkers::defaultStrongText()
{
    return QStringLiteral(".git; .hg; .svn; .vs; .vscode; .idea; .claude; *.sln; *.slnx");
}

QString ProjectMarkers::defaultWeakText()
{
    return QStringLiteral("CMakeLists.txt; *.csproj; *.vcxproj; *.pro; meson.build; Makefile; package.json; "
                          "pyproject.toml; setup.py; composer.json; Cargo.toml; go.mod; pom.xml; build.gradle; "
                          "build.gradle.kts");
}

ProjectMarkers ProjectMarkers::defaults()
{
    return {splitList(defaultStrongText()), splitList(defaultWeakText())};
}

ProjectMarkers ProjectMarkers::fromText(const QString &strong, const QString &weak)
{
    ProjectMarkers markers{splitList(strong), splitList(weak)};
    if (markers.strong.isEmpty())
        markers.strong = splitList(defaultStrongText());
    if (markers.weak.isEmpty())
        markers.weak = splitList(defaultWeakText());
    return markers;
}

ProjectRoot findProjectRoot(const QString &path, const ProjectMarkers &markers)
{
    const QString home = QDir::cleanPath(QDir::homePath());
    const QString start = folderOf(path);
    // Files below the home folder never get it (or anything above) as their project.
    const bool belowHome = !home.isEmpty() && folderContains(home, start) && start.compare(home, pathCase()) != 0;
    ProjectRoot weak;
    bool chainBroken = false;
    ProjectRoot strong;
    walkUpwards(start, [&](const QDir &dir) {
        const QString folder = QDir::cleanPath(dir.absolutePath());
        if (belowHome && folderContains(folder, home))
            return true;
        if (const QString marker = firstMarkerIn(dir, markers.strong); !marker.isEmpty()) {
            strong = {folder, marker, true};
            return true;
        }
        if (!chainBroken) {
            if (const QString marker = firstMarkerIn(dir, markers.weak); !marker.isEmpty())
                weak = {folder, marker, false};
            else if (weak.isValid())
                chainBroken = true;
        }
        return false;
    });
    return strong.isValid() ? strong : weak;
}

} // namespace wplus

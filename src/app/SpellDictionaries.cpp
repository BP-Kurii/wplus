#include "SpellDictionaries.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QLocale>
#include <QSaveFile>

#include <algorithm>

namespace wplus::SpellDictionaries {

namespace {

// The languages with both files in `root`.
QStringList languagesIn(const QString &root)
{
    QStringList ids;
    if (root.isEmpty())
        return ids;
    const QDir dir(root);
    for (const QString &id : dir.entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name)) {
        if (QFile::exists(dir.filePath(id + QStringLiteral("/index.aff"))) && QFile::exists(dir.filePath(id + QStringLiteral("/index.dic"))))
            ids << id;
    }
    return ids;
}

} // namespace

QString folder(const QString &dataDirectory)
{
    return dataDirectory + QStringLiteral("/dictionaries");
}

QString bundledFolder()
{
    if (qEnvironmentVariableIsSet("WPLUS_DICTIONARY_DIR")) {
        const QString dir = qEnvironmentVariable("WPLUS_DICTIONARY_DIR");
        return dir == QLatin1String("none") ? QString() : dir;
    }
    const QString besideProgram = QCoreApplication::applicationDirPath() + QStringLiteral("/dictionaries");
#ifdef WPLUS_INSTALLED_DICTIONARY_DIR
    const QString installed =
        QDir::cleanPath(QCoreApplication::applicationDirPath() + QLatin1Char('/') + QStringLiteral(WPLUS_INSTALLED_DICTIONARY_DIR));
    if (!QFileInfo::exists(besideProgram) && QFileInfo::exists(installed))
        return installed;
#endif
    return besideProgram;
}

QStringList installed(const QString &dataDirectory)
{
    QStringList ids = languagesIn(folder(dataDirectory));
    for (const QString &id : languagesIn(bundledFolder())) {
        if (!ids.contains(id))
            ids << id;
    }
    std::sort(ids.begin(), ids.end());
    return ids;
}

QString folderOf(const QString &dataDirectory, const QString &id)
{
    for (const QString &root : {folder(dataDirectory), bundledFolder()}) {
        if (languagesIn(root).contains(id))
            return root;
    }
    return {};
}

bool isUsers(const QString &dataDirectory, const QString &id)
{
    return languagesIn(folder(dataDirectory)).contains(id);
}

std::vector<SpellLanguage> languagesFor(const QString &dataDirectory, const QStringList &chosen)
{
    const QStringList available = installed(dataDirectory);
    QStringList ids;
    for (const QString &id : chosen) {
        if (available.contains(id) && !ids.contains(id))
            ids << id;
    }
    if (chosen.isEmpty()) {
        // The system's language ("de_AT" -> "de-AT", then "de"), and English.
        const QString name = QLocale::system().name();
        const QString region = QString(name).replace(QLatin1Char('_'), QLatin1Char('-'));
        const QString base = name.section(QLatin1Char('_'), 0, 0);
        if (available.contains(region))
            ids << region;
        else if (available.contains(base))
            ids << base;
        if (base != QLatin1String("en") && available.contains(QStringLiteral("en")))
            ids << QStringLiteral("en");
    }
    std::vector<SpellLanguage> languages;
    for (const QString &id : ids) {
        const QDir root(folderOf(dataDirectory, id));
        languages.push_back({id, root.filePath(id + QStringLiteral("/index.aff")), root.filePath(id + QStringLiteral("/index.dic"))});
    }
    return languages;
}

QString displayName(const QString &id)
{
    const QLocale locale(QString(id).replace(QLatin1Char('-'), QLatin1Char('_')));
    if (locale.language() == QLocale::C)
        return id;
    QString name = QLocale::languageToString(locale.language());
    // The UI language's name of the language would need translations of all of them; the
    // native name is what the speakers know.
    const QString native = locale.nativeLanguageName();
    if (!native.isEmpty())
        name = native.left(1).toUpper() + native.mid(1);
    if (id.contains(QLatin1Char('-'))) {
        const QString territory = locale.nativeTerritoryName();
        name += QStringLiteral(" (") + (territory.isEmpty() ? id.section(QLatin1Char('-'), 1) : territory) + QLatin1Char(')');
    }
    return name;
}

QStringList userWords(const QString &dataDirectory)
{
    QFile file(folder(dataDirectory) + QStringLiteral("/user.txt"));
    if (!file.open(QIODevice::ReadOnly))
        return {};
    QStringList words;
    for (const QByteArray &line : file.readAll().split('\n')) {
        const QString word = QString::fromUtf8(line).trimmed();
        if (!word.isEmpty() && !words.contains(word))
            words << word;
    }
    return words;
}

bool setUserWords(const QString &dataDirectory, const QStringList &words)
{
    QDir().mkpath(folder(dataDirectory));
    QSaveFile file(folder(dataDirectory) + QStringLiteral("/user.txt"));
    if (!file.open(QIODevice::WriteOnly))
        return false;
    QStringList sorted = words;
    sorted.removeDuplicates();
    sorted.sort(Qt::CaseInsensitive);
    for (const QString &word : sorted)
        file.write(word.toUtf8() + '\n');
    return file.commit();
}

bool addUserWord(const QString &dataDirectory, const QString &word)
{
    QStringList words = userWords(dataDirectory);
    if (words.contains(word))
        return true;
    words << word;
    return setUserWords(dataDirectory, words);
}

} // namespace wplus::SpellDictionaries

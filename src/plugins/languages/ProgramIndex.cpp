#include "ProgramIndex.h"

#include <QDir>
#include <QFileInfo>

#include <algorithm>

namespace wplus::languages {

namespace {
constexpr qint64 kRefreshSeconds = 300; // the PATH rarely changes while w+ runs
}

ProgramIndex &ProgramIndex::instance()
{
    static ProgramIndex index;
    return index;
}

void ProgramIndex::setSearchPath(const QStringList &folders)
{
    QMutexLocker lock(&m_mutex);
    m_searchPath = folders;
    m_customPath = !folders.isEmpty();
    m_programs.reset();
}

std::shared_ptr<const ProgramIndex::Programs> ProgramIndex::programs(bool build)
{
    {
        QMutexLocker lock(&m_mutex);
        const bool fresh = m_programs && m_programs->built.secsTo(QDateTime::currentDateTimeUtc()) < kRefreshSeconds;
        if (fresh || !build)
            return m_programs;
    }
    // Scanned outside the lock: the GUI thread keeps getting the old index meanwhile.
    std::shared_ptr<const Programs> scanned = scan();
    QMutexLocker lock(&m_mutex);
    m_programs = scanned;
    return m_programs;
}

bool ProgramIndex::contains(const QString &name)
{
    const std::shared_ptr<const Programs> index = programs(true);
    if (!index)
        return true; // nothing known: no hint
#ifdef Q_OS_WIN
    const QString lower = name.toLower();
    return index->files.contains(lower) || index->names.contains(lower);
#else
    return index->files.contains(name);
#endif
}

std::shared_ptr<const ProgramIndex::Programs> ProgramIndex::scan() const
{
    auto programs = std::make_shared<Programs>();
    QStringList folders;
    {
        QMutexLocker lock(const_cast<QMutex *>(&m_mutex));
        folders = m_customPath ? m_searchPath
                               : QString::fromLocal8Bit(qgetenv("PATH")).split(QDir::listSeparator(), Qt::SkipEmptyParts);
    }
#ifdef Q_OS_WIN
    QString pathext = QString::fromLocal8Bit(qgetenv("PATHEXT"));
    if (pathext.isEmpty())
        pathext = QStringLiteral(".COM;.EXE;.BAT;.CMD");
    for (const QString &e : pathext.split(QLatin1Char(';'), Qt::SkipEmptyParts))
        programs->extensions << e.trimmed().toLower();
#endif
    QSet<QString> seen;
    for (QString folder : std::as_const(folders)) {
        folder = folder.trimmed();
        if (folder.startsWith(QLatin1Char('"')) && folder.endsWith(QLatin1Char('"')))
            folder = folder.mid(1, folder.size() - 2);
        const QString key = QDir::cleanPath(folder).toLower();
        if (folder.isEmpty() || seen.contains(key))
            continue;
        seen.insert(key);
#ifdef Q_OS_WIN
        for (const QString &file : QDir(folder).entryList(QDir::Files)) {
            const QString lower = file.toLower();
            const qsizetype dot = lower.lastIndexOf(QLatin1Char('.'));
            programs->files.insert(lower);
            if (dot > 0 && programs->extensions.contains(lower.mid(dot)))
                programs->names.insert(lower.left(dot));
        }
#else
        for (const QString &file : QDir(folder).entryList(QDir::Files | QDir::Executable)) {
            programs->files.insert(file);
            programs->names.insert(file);
        }
#endif
    }
    programs->display = QStringList(programs->names.cbegin(), programs->names.cend());
    std::sort(programs->display.begin(), programs->display.end(),
              [](const QString &a, const QString &b) { return a.compare(b, Qt::CaseInsensitive) < 0; });
    programs->built = QDateTime::currentDateTimeUtc();
    return programs;
}

} // namespace wplus::languages

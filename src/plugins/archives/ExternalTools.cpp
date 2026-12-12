#include "ExternalTools.h"

#include <QCoreApplication>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QStandardPaths>
#include <QTemporaryDir>

namespace wplus::archives {

namespace {

QString tr(const char *text)
{
    return QCoreApplication::translate("wplus::archives", text);
}

QString onPath(std::initializer_list<const char *> names)
{
    for (const char *name : names)
        if (const QString found = QStandardPaths::findExecutable(QString::fromLatin1(name)); !found.isEmpty())
            return found;
    return {};
}

// A program below one of the Program Files folders (Windows), e.g. "7-Zip/7z.exe".
QString inProgramFiles(std::initializer_list<const char *> relatives)
{
#ifdef Q_OS_WIN
    for (const QString &base : {qEnvironmentVariable("ProgramW6432"), qEnvironmentVariable("ProgramFiles"),
                                qEnvironmentVariable("ProgramFiles(x86)")}) {
        if (base.isEmpty())
            continue;
        for (const char *relative : relatives) {
            const QString path = QDir::cleanPath(base + QLatin1Char('/') + QString::fromLatin1(relative));
            if (QFileInfo(path).isExecutable())
                return path;
        }
    }
#else
    Q_UNUSED(relatives);
#endif
    return {};
}

QString firstOf(const QString &a, const QString &b)
{
    return a.isEmpty() ? b : a;
}

QString nativePath(const QString &path)
{
    return QDir::toNativeSeparators(path);
}

// Runs `program`; its standard output goes to `sink` (none: dropped). False and `error` set if it
// could not be started, failed or was cancelled.
bool run(const QString &name, const QString &program, const QStringList &arguments, const Sink &sink,
         const std::atomic_bool &cancelled, QString &error)
{
    QProcess process;
    process.setProgram(program);
    process.setArguments(arguments);
    process.setStandardInputFile(QProcess::nullDevice());
    if (!sink)
        process.setStandardOutputFile(QProcess::nullDevice());
    process.start(QIODevice::ReadOnly);
    if (!process.waitForStarted(10000)) {
        error = tr("%1 could not be started: %2").arg(name, process.errorString());
        return false;
    }
    bool written = true;
    const auto drain = [&] {
        if (!sink)
            return;
        const QByteArray bytes = process.readAllStandardOutput();
        if (written && !bytes.isEmpty() && !sink(bytes.constData(), bytes.size()))
            written = false;
    };
    while (process.state() != QProcess::NotRunning) {
        if (cancelled) {
            process.kill();
            process.waitForFinished(5000);
            error = tr("Cancelled.");
            return false;
        }
        process.waitForReadyRead(200);
        drain();
    }
    drain();
    if (process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0) {
        QStringList lines;
        for (const QString &line : QString::fromLocal8Bit(process.readAllStandardError()).split(QLatin1Char('\n')))
            if (!line.trimmed().isEmpty())
                lines << line.trimmed();
        error = tr("%1 could not unpack the file: %2")
                    .arg(name, lines.isEmpty() ? tr("exit code %1").arg(process.exitCode()) : lines.join(QLatin1Char(' ')));
        return false;
    }
    if (!written) {
        error = tr("The file could not be written.");
        return false;
    }
    return true;
}

} // namespace

std::vector<ToolKind> allTools()
{
    return {ToolKind::UnRar, ToolKind::SevenZip, ToolKind::CabExtract, ToolKind::Unar, ToolKind::Bsdtar,
            ToolKind::Unzip, ToolKind::Zstd, ToolKind::WinRar, ToolKind::Bandizip};
}

QString toolId(ToolKind kind)
{
    switch (kind) {
    case ToolKind::UnRar: return QStringLiteral("unrar");
    case ToolKind::SevenZip: return QStringLiteral("7zip");
    case ToolKind::CabExtract: return QStringLiteral("cabextract");
    case ToolKind::Unar: return QStringLiteral("unar");
    case ToolKind::Bsdtar: return QStringLiteral("bsdtar");
    case ToolKind::Unzip: return QStringLiteral("unzip");
    case ToolKind::Zstd: return QStringLiteral("zstd");
    case ToolKind::WinRar: return QStringLiteral("winrar");
    case ToolKind::Bandizip: return QStringLiteral("bandizip");
    }
    return {};
}

QString toolName(ToolKind kind)
{
    switch (kind) {
    case ToolKind::UnRar: return QStringLiteral("UnRAR");
    case ToolKind::SevenZip: return QStringLiteral("7-Zip");
    case ToolKind::CabExtract: return QStringLiteral("cabextract");
    case ToolKind::Unar: return QStringLiteral("The Unarchiver (unar)");
#ifdef Q_OS_WIN
    case ToolKind::Bsdtar: return QStringLiteral("tar (libarchive)");
#else
    case ToolKind::Bsdtar: return QStringLiteral("bsdtar (libarchive)");
#endif
    case ToolKind::Unzip: return QStringLiteral("UnZip");
    case ToolKind::Zstd: return QStringLiteral("zstd");
    case ToolKind::WinRar: return QStringLiteral("WinRAR");
    case ToolKind::Bandizip: return QStringLiteral("Bandizip");
    }
    return {};
}

bool toolReads(ToolKind kind, ArchiveKind archive)
{
    const bool rar = archive == ArchiveKind::Rar4 || archive == ArchiveKind::Rar5;
    const bool common = rar || archive == ArchiveKind::Zip || archive == ArchiveKind::SevenZip || archive == ArchiveKind::Cab
                        || archive == ArchiveKind::Iso || archive == ArchiveKind::Lzh;
    switch (kind) {
    case ToolKind::UnRar: return rar;
    case ToolKind::SevenZip: return common || archive == ArchiveKind::Zstd || archive == ArchiveKind::Arj;
    case ToolKind::CabExtract: return archive == ArchiveKind::Cab;
    case ToolKind::Unar: return common || archive == ArchiveKind::Arj;
    case ToolKind::Bsdtar: return common || archive == ArchiveKind::Lz4; // libarchive reads no ARJ
    case ToolKind::Unzip: return archive == ArchiveKind::Zip;
    case ToolKind::Zstd: return archive == ArchiveKind::Zstd || archive == ArchiveKind::Lz4; // zstd also reads .lz4
    case ToolKind::WinRar: return common || archive == ArchiveKind::Zstd || archive == ArchiveKind::Arj;
    case ToolKind::Bandizip: return common || archive == ArchiveKind::Zstd || archive == ArchiveKind::Arj;
    }
    return false;
}

QString findTool(ToolKind kind)
{
    switch (kind) {
    case ToolKind::UnRar: return firstOf(onPath({"unrar", "rar"}), inProgramFiles({"WinRAR/UnRAR.exe"}));
    case ToolKind::SevenZip:
        return firstOf(onPath({"7z", "7zz", "7za"}), inProgramFiles({"7-Zip/7z.exe", "PeaZip/res/bin/7z/7z.exe"}));
    case ToolKind::CabExtract: return onPath({"cabextract"});
    case ToolKind::Unar: return onPath({"unar"});
    case ToolKind::Bsdtar: {
        if (const QString found = onPath({"bsdtar"}); !found.isEmpty())
            return found;
#ifdef Q_OS_WIN
        // Windows' own tar.exe is bsdtar; a "tar" on PATH may be GNU tar (Git), which reads no ZIP.
        const QString windows = QDir::cleanPath(qEnvironmentVariable("SystemRoot") + QStringLiteral("/System32/tar.exe"));
        if (!qEnvironmentVariableIsEmpty("SystemRoot") && QFileInfo(windows).isExecutable())
            return windows;
#endif
        return {};
    }
    case ToolKind::Unzip: return onPath({"unzip"});
    case ToolKind::Zstd: return onPath({"zstd"});
#ifdef Q_OS_WIN
    case ToolKind::WinRar: return inProgramFiles({"WinRAR/WinRAR.exe"});
    case ToolKind::Bandizip: return firstOf(onPath({"bz"}), inProgramFiles({"Bandizip/bz.exe"}));
#else
    case ToolKind::WinRar:
    case ToolKind::Bandizip: return {};
#endif
    }
    return {};
}

std::vector<ExternalTool> externalTools(const ToolSettings &settings)
{
    std::vector<ExternalTool> tools;
    if (qEnvironmentVariableIsSet("WPLUS_ARCHIVE_TOOLS")) {
        const QString chosen = qEnvironmentVariable("WPLUS_ARCHIVE_TOOLS");
        if (chosen == QLatin1String("none"))
            return tools;
        for (const QString &item : chosen.split(QLatin1Char(','), Qt::SkipEmptyParts)) {
            const QString id = item.section(QLatin1Char('='), 0, 0).trimmed();
            const QString path = item.section(QLatin1Char('='), 1).trimmed();
            for (const ToolKind kind : allTools()) {
                if (toolId(kind) != id)
                    continue;
                const QString program = path.isEmpty() ? findTool(kind) : path;
                if (!program.isEmpty())
                    tools.push_back({kind, program});
            }
        }
        return tools;
    }
    for (const ToolKind kind : allTools()) {
        const QString id = toolId(kind);
        if (settings.disabled.contains(id))
            continue;
        const QString own = settings.paths.value(id);
        const QString program = own.isEmpty() ? findTool(kind) : (QFileInfo(own).isExecutable() ? own : QString());
        if (!program.isEmpty())
            tools.push_back({kind, program});
    }
    return tools;
}

bool mayUnpackExternally(const ArchiveListing &listing, int index)
{
    if (index < 0 || index >= int(listing.entries.size()))
        return false;
    const ArchiveEntry &entry = listing.entries[size_t(index)];
    if (entry.directory || entry.data < 0 || entry.data >= int(listing.data.size()))
        return false;
    const QString why = listing.data[size_t(entry.data)].unsupported;
    if (why.isEmpty() || why == encryptedFile() || why == splitFile())
        return false;
    // Archives the programs open by themselves, with the same paths as ours (not several
    // archives in one program: their paths start with a folder of ours).
    return !toolNamesFor(listing.kind).isEmpty();
}

std::vector<ExternalTool> toolsFor(const std::vector<ExternalTool> &tools, const ArchiveListing &listing, int entry)
{
    std::vector<ExternalTool> usable;
    if (!mayUnpackExternally(listing, entry))
        return usable;
#ifdef Q_OS_WIN
    bool ascii = true;
    for (const QChar c : listing.entries[size_t(entry)].path)
        ascii = ascii && c.unicode() < 0x80;
#endif
    // A name like "-o..." would be read as an option by the programs that get the name without
    // a "--" before it (some do not understand "--" at all); a file inside an archive may be
    // named anything.
    const QString &path = listing.entries[size_t(entry)].path;
    if (path.startsWith(QLatin1Char('@')))
        return usable; // a list file for 7-Zip and RAR, even after "--"
    const bool optionLike = path.startsWith(QLatin1Char('-'));
    for (const ExternalTool &tool : tools) {
        if (optionLike && tool.kind != ToolKind::SevenZip && tool.kind != ToolKind::UnRar && tool.kind != ToolKind::WinRar
            && tool.kind != ToolKind::Zstd)
            continue;
#ifdef Q_OS_WIN
        // unzip on Windows (Git's MSYS copy, old Info-ZIP builds) takes names in the ANSI code
        // page and matches no other name.
        if (tool.kind == ToolKind::Unzip && !ascii)
            continue;
#endif
        if (toolReads(tool.kind, listing.kind))
            usable.push_back(tool);
    }
    return usable;
}

QStringList toolNamesFor(ArchiveKind archive)
{
    QStringList names;
    for (const ToolKind kind : allTools()) {
#ifndef Q_OS_WIN
        if (kind == ToolKind::WinRar || kind == ToolKind::Bandizip)
            continue;
#endif
        if (toolReads(kind, archive))
            names << toolName(kind);
    }
    return names;
}

bool unpackThroughFolder(const QString &name, const QString &program, const std::function<QStringList(const QString &)> &arguments,
                         const QString &entryPath, const Sink &sink, const std::atomic_bool &cancelled, QString &error)
{
    QTemporaryDir folder(QDir::tempPath() + QStringLiteral("/wplus-unpack-XXXXXX"));
    if (!folder.isValid()) {
        error = tr("No temporary folder could be made.");
        return false;
    }
    if (!run(name, program, arguments(folder.path()), nullptr, cancelled, error))
        return false;
    QString path = folder.filePath(entryPath);
    if (!QFileInfo(path).isFile()) { // a name the program changed: the one file it wrote
        QStringList files;
        for (QDirIterator it(folder.path(), QDir::Files | QDir::Hidden, QDirIterator::Subdirectories); it.hasNext();)
            files << it.next();
        if (files.size() != 1) {
            error = tr("%1 did not find the file in the archive.").arg(name);
            return false;
        }
        path = files.first();
    }
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        error = tr("%1 did not find the file in the archive.").arg(name);
        return false;
    }
    while (!file.atEnd()) {
        if (cancelled) {
            error = tr("Cancelled.");
            return false;
        }
        const QByteArray bytes = file.read(1 << 20);
        if (bytes.isEmpty() && file.error() != QFile::NoError) {
            error = file.errorString();
            return false;
        }
        if (!bytes.isEmpty() && !sink(bytes.constData(), bytes.size())) {
            error = tr("The file could not be written.");
            return false;
        }
    }
    return true;
}

bool unpackWithTool(const ExternalTool &tool, const QString &archive, const QString &entryPath, const Sink &sink,
                    const std::atomic_bool &cancelled, QString &error)
{
    const QString name = toolName(tool.kind);
    const QString file = nativePath(archive);
    switch (tool.kind) {
    case ToolKind::UnRar:
        // p: to standard output, -inul: no messages, -p-: never ask for a password, -cfg-: not
        // the user's configuration.
        return run(name, tool.program,
                   {QStringLiteral("p"), QStringLiteral("-inul"), QStringLiteral("-p-"), QStringLiteral("-cfg-"), QStringLiteral("--"),
                    file, nativePath(entryPath)},
                   sink, cancelled, error);
    case ToolKind::SevenZip:
        // x: with paths, -so: to standard output, -p: an empty password (never asks), -spd: no
        // wildcards in names, -bd: no progress.
        return run(name, tool.program,
                   {QStringLiteral("x"), QStringLiteral("-so"), QStringLiteral("-p"), QStringLiteral("-spd"), QStringLiteral("-bd"),
                    QStringLiteral("-y"), QStringLiteral("--"), file, nativePath(entryPath)},
                   sink, cancelled, error);
    case ToolKind::CabExtract:
        return run(name, tool.program, {QStringLiteral("-q"), QStringLiteral("-p"), QStringLiteral("-F"), entryPath, file}, sink,
                   cancelled, error);
    case ToolKind::Unar:
        return run(name, tool.program,
                   {QStringLiteral("-q"), QStringLiteral("-o"), QStringLiteral("-"), file, entryPath},
                   sink, cancelled, error);
    case ToolKind::Bsdtar:
        return run(name, tool.program, {QStringLiteral("-x"), QStringLiteral("-O"), QStringLiteral("-f"), file, entryPath}, sink,
                   cancelled, error);
    case ToolKind::Unzip: {
        qint64 written = 0;
        const Sink counting = [&](const char *bytes, qint64 length) {
            written += length;
            return sink(bytes, length);
        };
        if (run(name, tool.program, {QStringLiteral("-p"), QStringLiteral("-qq"), file, entryPath}, counting, cancelled, error))
            return true;
#ifndef Q_OS_WIN
        // A UTF-8 name without the UTF-8 flag (macOS, some Windows programs): our reader takes it
        // as UTF-8, unzip as code page 437 and matches nothing. Debian's unzip reads such names
        // as UTF-8 with -O; tried only when nothing came out, so no byte is written twice.
        bool ascii = true;
        for (const QChar c : entryPath)
            ascii = ascii && c.unicode() < 0x80;
        if (!ascii && written == 0 && !cancelled) {
            QString retryError;
            if (run(name, tool.program, {QStringLiteral("-p"), QStringLiteral("-qq"), QStringLiteral("-O"), QStringLiteral("UTF-8"), file, entryPath},
                    counting, cancelled, retryError))
                return true;
        }
#endif
        return false;
    }
    case ToolKind::Zstd: // the one file of a .zst
        return run(name, tool.program, {QStringLiteral("-d"), QStringLiteral("-c"), QStringLiteral("-q"), QStringLiteral("--"), file},
                   sink, cancelled, error);
    case ToolKind::WinRar:
        // x into a folder; -ibck: in the background without a window, -inul: no messages.
        return unpackThroughFolder(
            name, tool.program,
            [&](const QString &folder) {
                return QStringList{QStringLiteral("x"), QStringLiteral("-ibck"), QStringLiteral("-inul"), QStringLiteral("-p-"),
                                   QStringLiteral("-cfg-"), QStringLiteral("-y"), QStringLiteral("--"), file, nativePath(entryPath),
                                   nativePath(folder) + QDir::separator()};
            },
            entryPath, sink, cancelled, error);
    case ToolKind::Bandizip:
        return unpackThroughFolder(
            name, tool.program,
            [&](const QString &folder) {
                return QStringList{QStringLiteral("x"), QStringLiteral("-y"), QStringLiteral("-aoa"),
                                   QStringLiteral("-o:") + nativePath(folder), file, nativePath(entryPath)};
            },
            entryPath, sink, cancelled, error);
    }
    return false;
}

} // namespace wplus::archives

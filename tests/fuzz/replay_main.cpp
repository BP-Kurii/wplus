// Runs every fuzz target over its seeds and over the inputs that once failed
// (findings/<target>/*), without libFuzzer: a CTest in every build, so a fixed crash stays
// fixed. Usage: wplus_fuzz_replay <findings folder> [<target>=<seed folder> ...]
// --decoder-seeds <archive folder> <output folder> writes seeds for the decoder target.
#include "FuzzTargets.h"

#include <QCoreApplication>
#include <QDir>
#include <QDirIterator>
#include <QFile>

#include <cstdio>

namespace {

int replay(const QByteArray &target, const QString &folder, bool recursive)
{
    int count = 0;
    QDirIterator it(folder, QDir::Files, recursive ? QDirIterator::Subdirectories : QDirIterator::NoIteratorFlags);
    while (it.hasNext()) {
        const QString path = it.next();
        QFile file(path);
        if (file.size() > wplus::fuzz::maxInput(target) || !file.open(QIODevice::ReadOnly))
            continue;
        const QByteArray bytes = file.readAll();
        std::fprintf(stderr, "%s %s\n", target.constData(), qPrintable(path)); // the last line names a crash's input
        wplus::fuzz::run(target, reinterpret_cast<const uint8_t *>(bytes.constData()), size_t(bytes.size()));
        ++count;
    }
    return count;
}

} // namespace

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    const QStringList args = app.arguments().mid(1);
    if (args.isEmpty()) {
        std::fprintf(stderr, "usage: wplus_fuzz_replay <findings folder> [<target>=<seed folder> ...]\n"
                             "       wplus_fuzz_replay --decoder-seeds <archive folder> <output folder>\n");
        return 2;
    }
    if (args.size() == 3 && args[0] == QLatin1String("--decoder-seeds")) {
        std::printf("%d seeds written\n", wplus::fuzz::writeDecoderSeeds(args[1], args[2]));
        return 0;
    }
    wplus::fuzz::initialize();
    int total = 0;
    for (const QString &target : wplus::fuzz::targetNames())
        total += replay(target.toLatin1(), QDir(args[0]).filePath(target), true);
    for (const QString &seed : args.mid(1)) {
        const qsizetype eq = seed.indexOf(QLatin1Char('='));
        if (eq <= 0 || !wplus::fuzz::targetNames().contains(seed.left(eq))) {
            std::fprintf(stderr, "unknown target in %s\n", qPrintable(seed));
            return 2;
        }
        total += replay(seed.left(eq).toLatin1(), seed.mid(eq + 1), true);
    }
    std::printf("%d inputs replayed without a crash\n", total);
    return 0;
}

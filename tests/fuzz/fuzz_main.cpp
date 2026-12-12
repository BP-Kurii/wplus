// libFuzzer entry: WPLUS_FUZZ_TARGET names the target (tools/fuzz/run_fuzz.py sets it).
#include "FuzzTargets.h"

#include <QCoreApplication>

#include <cstdio>
#include <cstdlib>

namespace {
QByteArray g_target;
}

extern "C" int LLVMFuzzerInitialize(int *argc, char ***argv)
{
    static QCoreApplication app(*argc, *argv);
    g_target = qgetenv("WPLUS_FUZZ_TARGET");
    if (!wplus::fuzz::targetNames().contains(QString::fromLatin1(g_target))) {
        std::fprintf(stderr, "WPLUS_FUZZ_TARGET must be one of: %s\n",
                     qPrintable(wplus::fuzz::targetNames().join(QStringLiteral(", "))));
        std::exit(2);
    }
    wplus::fuzz::initialize();
    return 0;
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    wplus::fuzz::run(g_target, data, size);
    return 0;
}

#pragma once

#include <QByteArray>
#include <QStringList>

// The fuzz targets: each reads one input the way w+ reads a file from someone else.
// fuzz_main.cpp runs one of them under libFuzzer (WPLUS_FUZZ_TARGET), replay_main.cpp runs
// the seeds and the inputs that once failed (tests/fuzz/findings/<target>) in every build.
namespace wplus::fuzz {

QStringList targetNames();
// The longest input worth running (the fuzzer's -max_len).
qint64 maxInput(const QByteArray &target);
// Prepares what the targets share (formats, language descriptions); call once.
void initialize();
// Runs `target` on `data`; false for an unknown target.
bool run(const QByteArray &target, const uint8_t *data, size_t size);
// Seeds for the decoder target: the packed streams of the archives in `archiveFolder` (one
// coder each, read from the file) in its input layout; the number written.
int writeDecoderSeeds(const QString &archiveFolder, const QString &outFolder);

} // namespace wplus::fuzz

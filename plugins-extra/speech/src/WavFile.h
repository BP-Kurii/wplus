#pragma once

#include <QString>

#include <vector>

namespace speech {

// Reads a PCM WAV file (16-bit or float, any channels) as 16 kHz mono samples, for tests and
// for trying a model without a microphone. Other sample rates are resampled linearly.
std::vector<float> readWav(const QString &path, QString *error = nullptr);
// Writes 16 kHz mono samples as a 16-bit PCM WAV file (the diagnosis recordings).
bool writeWav(const QString &path, const std::vector<float> &samples, QString *error = nullptr);

} // namespace speech

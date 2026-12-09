#include "WavFile.h"

#include <QFile>
#include <QtEndian>

#include <algorithm>
#include <cstring>

namespace speech {

std::vector<float> readWav(const QString &path, QString *error)
{
    const auto fail = [error](const QString &text) {
        if (error)
            *error = text;
        return std::vector<float>{};
    };
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return fail(file.errorString());
    const QByteArray data = file.readAll();
    if (data.size() < 12 || !data.startsWith("RIFF") || data.mid(8, 4) != "WAVE")
        return fail(QStringLiteral("not a WAV file"));
    int format = 0;
    int channels = 0;
    int rate = 0;
    int bits = 0;
    QByteArray pcm;
    for (qsizetype at = 12; at + 8 <= data.size();) {
        const QByteArray id = data.mid(at, 4);
        const qsizetype size = qFromLittleEndian<quint32>(data.constData() + at + 4);
        const char *body = data.constData() + at + 8;
        if (at + 8 + size > data.size())
            break;
        if (id == "fmt " && size >= 16) {
            format = qFromLittleEndian<quint16>(body);
            channels = qFromLittleEndian<quint16>(body + 2);
            rate = int(qFromLittleEndian<quint32>(body + 4));
            bits = qFromLittleEndian<quint16>(body + 14);
        } else if (id == "data") {
            pcm = data.mid(at + 8, size);
        }
        at += 8 + size + (size & 1);
    }
    if (channels <= 0 || rate <= 0 || pcm.isEmpty())
        return fail(QStringLiteral("no audio in the file"));
    const bool isFloat = format == 3 && bits == 32;
    if (!(format == 1 && bits == 16) && !isFloat)
        return fail(QStringLiteral("only 16-bit PCM and 32-bit float WAV files are read"));
    const int bytes = bits / 8;
    const qsizetype frames = pcm.size() / (bytes * channels);
    std::vector<float> mono(size_t(frames), 0.0f);
    for (qsizetype f = 0; f < frames; ++f) {
        float sum = 0;
        for (int c = 0; c < channels; ++c) {
            const char *p = pcm.constData() + (f * channels + c) * bytes;
            if (isFloat) {
                float v;
                std::memcpy(&v, p, 4);
                sum += v;
            } else {
                sum += float(qFromLittleEndian<qint16>(p)) / 32768.0f;
            }
        }
        mono[size_t(f)] = sum / float(channels);
    }
    if (rate == 16000)
        return mono;
    const double step = double(rate) / 16000.0;
    std::vector<float> out(size_t(double(mono.size()) / step));
    for (size_t i = 0; i < out.size(); ++i) {
        const double pos = double(i) * step;
        const size_t a = size_t(pos);
        const size_t b = std::min(a + 1, mono.size() - 1);
        const float t = float(pos - double(a));
        out[i] = mono[a] * (1 - t) + mono[b] * t;
    }
    return out;
}

bool writeWav(const QString &path, const std::vector<float> &samples, QString *error)
{
    QByteArray pcm(qsizetype(samples.size()) * 2, Qt::Uninitialized);
    for (size_t i = 0; i < samples.size(); ++i) {
        const float clamped = std::max(-1.0f, std::min(1.0f, samples[i]));
        qToLittleEndian<qint16>(qint16(clamped * 32767.0f), pcm.data() + i * 2);
    }
    QByteArray header;
    const auto put32 = [&header](quint32 value) {
        char bytes[4];
        qToLittleEndian<quint32>(value, bytes);
        header.append(bytes, 4);
    };
    const auto put16 = [&header](quint16 value) {
        char bytes[2];
        qToLittleEndian<quint16>(value, bytes);
        header.append(bytes, 2);
    };
    header.append("RIFF");
    put32(quint32(36 + pcm.size()));
    header.append("WAVEfmt ");
    put32(16);
    put16(1);         // PCM
    put16(1);         // mono
    put32(16000);     // samples per second
    put32(16000 * 2); // bytes per second
    put16(2);         // bytes per frame
    put16(16);        // bits
    header.append("data");
    put32(quint32(pcm.size()));
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate) || file.write(header + pcm) != header.size() + pcm.size()) {
        if (error)
            *error = file.errorString();
        return false;
    }
    return true;
}

} // namespace speech

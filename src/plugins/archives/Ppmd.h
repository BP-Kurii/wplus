#pragma once

#include "ArchiveInput.h"

#include <memory>
#include <vector>

// PPMd: Dmitry Shkarin's prediction by partial matching, variant H, as 7-Zip uses it
// in 7z archives (coder 03 04 01, properties: order (1 byte), memory size (4 bytes)) with 7-Zip's
// range coder. The model, its memory allocator (12-byte units, the model restarts when the memory
// is full) and the escape estimation follow the published algorithm (PPMd var.H, public domain)
// exactly: encoder and decoder must build the same model byte for byte.
namespace wplus::archives {

class Ppmd7Model;

class Ppmd7Decoder : public Decoder
{
public:
    // `size`: what it puts out (7z always knows); `order` 2..64, `memory` the model's bytes.
    Ppmd7Decoder(ByteInput &input, int order, quint32 memory, qint64 size);
    ~Ppmd7Decoder() override;
    qint64 read(char *out, qint64 max) override;
    bool finished() const override { return m_done == m_size && m_error.isEmpty(); }
    QString error() const override { return m_error; }

private:
    bool start();
    quint32 byte();

    ByteInput &m_in;
    std::unique_ptr<Ppmd7Model> m_model;
    int m_order;
    quint32 m_memory;
    qint64 m_size;
    qint64 m_done = 0;
    bool m_started = false;
    QString m_error;
};

class Ppmd8Model;

// PPMd variant I revision 1 in ZIP files (method 98, APPNOTE 5.10): the data starts with two
// bytes (order - 1, memory in MB - 1, the restore method: restart or cut off), then the
// carry-less range coder. The same exactness as above (PPMd var.I rev.1, public domain).
class Ppmd8Decoder : public Decoder
{
public:
    Ppmd8Decoder(ByteInput &input, qint64 size);
    ~Ppmd8Decoder() override;
    qint64 read(char *out, qint64 max) override;
    bool finished() const override { return m_done == m_size && m_error.isEmpty(); }
    QString error() const override { return m_error; }

private:
    bool start();

    ByteInput &m_in;
    std::unique_ptr<Ppmd8Model> m_model;
    qint64 m_size;
    qint64 m_done = 0;
    bool m_started = false;
    QString m_error;
};

} // namespace wplus::archives

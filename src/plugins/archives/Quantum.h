#pragma once

#include <QByteArray>
#include <QString>

#include <array>

// Quantum (David Stafford's compression, method 2 of CAB): an adaptive arithmetic coder
// (16-bit, selectors for literals and three kinds of matches, models that resort themselves)
// over a window of 1 KB to 2 MB. One frame per CAB block (at most 32 KB): the arithmetic coder
// starts anew in each, the models and the window carry on. Matches never cross a frame.
// Written from the format's description (as in libmspack and 7-Zip); no code taken.
namespace wplus::archives {

class QuantumDecoder
{
public:
    explicit QuantumDecoder(int windowBits);
    static bool validWindow(int windowBits) { return windowBits >= 10 && windowBits <= 21; }

    // Decodes one frame from `input` into `out` (appended), `size` bytes.
    bool frame(const QByteArray &input, int size, QByteArray &out);
    QString error() const { return m_error; }

    struct Model
    {
        struct Symbol
        {
            quint16 symbol = 0;
            quint16 cumFreq = 0;
        };
        int entries = 0;
        int shiftsLeft = 4;
        std::array<Symbol, 65> symbols{};
        void init(int start, int count);
        void update();
    };

private:
    QByteArray m_window; // the output so far (only the last window size bytes are kept)
    bool m_valid;
    qint64 m_windowSize;
    Model m_literals[4];
    Model m_position3, m_position4, m_position, m_length, m_selector;
    QString m_error;
};

} // namespace wplus::archives

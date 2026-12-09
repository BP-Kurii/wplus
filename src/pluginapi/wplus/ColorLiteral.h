#pragma once

// Color values in text, header-only: found for the color preview of the editor, edited
// by the color picker in the same notation. Plugins may use it too.
// Recognized: #RGB, #RGBA, #RRGGBB, #RRGGBBAA (CSS: alpha last), rgb()/rgba() with commas or
// blanks ("rgb(255 0 0 / 50%)"), hsl()/hsla(). Not after a letter, digit, '&' or '#' (HTML
// entities, "##"); short forms made only of digits (#123, an issue number in Markdown) only
// when `digitShortForms` is set (e.g. for CSS).

#include <QByteArray>
#include <QByteArrayView>
#include <QColor>

#include <algorithm>
#include <cmath>
#include <optional>
#include <vector>

namespace wplus {

struct ColorLiteral
{
    enum class Kind : quint8 { Hex, Rgb, Hsl };
    qsizetype start = 0;
    qsizetype length = 0;
    QColor color;
    Kind kind = Kind::Hex;
    int hexDigits = 6;        // Hex: 3, 4, 6 or 8
    bool upper = false;       // Hex: written in capitals
    bool alpha = false;       // written with an alpha value (#RGBA, rgba(), a 4th value)
    bool commas = true;       // rgb()/hsl(): "1, 2, 3" (else "1 2 3")
    bool function4 = false;   // the name is rgba / hsla
};

namespace colordetail {

inline bool isHex(char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'); }
inline bool isWord(char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_'; }
inline int hex(char c) { return c <= '9' ? c - '0' : (c | 0x20) - 'a' + 10; }
inline char lower(char c) { return c >= 'A' && c <= 'Z' ? char(c + 32) : c; }

inline std::optional<ColorLiteral> hexAt(QByteArrayView line, qsizetype at, bool digitShortForms)
{
    if (at > 0 && (isWord(line[at - 1]) || line[at - 1] == '&' || line[at - 1] == '#'))
        return std::nullopt;
    qsizetype end = at + 1;
    bool letters = false;
    bool upper = false;
    while (end < line.size() && isHex(line[end]) && end - at <= 8) {
        letters = letters || !(line[end] >= '0' && line[end] <= '9');
        upper = upper || (line[end] >= 'A' && line[end] <= 'F');
        ++end;
    }
    const int digits = int(end - at - 1);
    if ((digits != 3 && digits != 4 && digits != 6 && digits != 8) || (end < line.size() && isWord(line[end])))
        return std::nullopt;
    if (digits <= 4 && !letters && !digitShortForms)
        return std::nullopt;
    const auto channel = [&](int index) {
        if (digits <= 4) {
            const int v = hex(line[at + 1 + index]);
            return v * 17;
        }
        return hex(line[at + 1 + 2 * index]) * 16 + hex(line[at + 2 + 2 * index]);
    };
    ColorLiteral literal;
    literal.start = at;
    literal.length = end - at;
    literal.kind = ColorLiteral::Kind::Hex;
    literal.hexDigits = digits;
    literal.upper = upper;
    literal.alpha = digits == 4 || digits == 8;
    literal.color = QColor(channel(0), channel(1), channel(2), literal.alpha ? channel(3) : 255);
    return literal;
}

// rgb(...) / hsl(...) at `at` (the name's first letter).
inline std::optional<ColorLiteral> functionAt(QByteArrayView line, qsizetype at)
{
    if (at > 0 && isWord(line[at - 1]))
        return std::nullopt;
    const bool rgb = lower(line[at]) == 'r';
    qsizetype p = at + 3;
    bool four = false;
    if (p < line.size() && lower(line[p]) == 'a') {
        four = true;
        ++p;
    }
    if (p >= line.size() || line[p] != '(')
        return std::nullopt;
    const qsizetype close = line.indexOf(')', p);
    if (close < 0 || close - p > 60)
        return std::nullopt;
    // Up to four numbers, each maybe with %, deg; separated by commas, blanks or '/'.
    double values[4] = {0, 0, 0, 1};
    bool percent[4] = {false, false, false, false};
    int count = 0;
    bool commas = false;
    qsizetype i = p + 1;
    while (i < close && count < 4) {
        while (i < close && (line[i] == ' ' || line[i] == ',' || line[i] == '/' || line[i] == '\t')) {
            commas = commas || line[i] == ',';
            ++i;
        }
        if (i >= close)
            break;
        qsizetype end = i;
        while (end < close && ((line[end] >= '0' && line[end] <= '9') || line[end] == '.' || line[end] == '-'))
            ++end;
        if (end == i)
            return std::nullopt;
        values[count] = QByteArray(line.sliced(i, end - i).data(), end - i).toDouble();
        if (end < close && line[end] == '%') {
            percent[count] = true;
            ++end;
        } else if (end + 3 <= close && line.sliced(end, 3) == "deg") {
            end += 3;
        }
        ++count;
        i = end;
    }
    while (i < close && line[i] == ' ')
        ++i;
    if ((count != 3 && count != 4) || i != close)
        return std::nullopt;
    const auto unit = [&](int index, double full) { // 0..1
        return std::clamp(percent[index] ? values[index] / 100.0 : values[index] / full, 0.0, 1.0);
    };
    ColorLiteral literal;
    literal.start = at;
    literal.length = close + 1 - at;
    literal.kind = rgb ? ColorLiteral::Kind::Rgb : ColorLiteral::Kind::Hsl;
    literal.alpha = count == 4;
    literal.commas = commas;
    literal.function4 = four;
    const double alpha = count == 4 ? unit(3, 1.0) : 1.0;
    if (rgb) {
        literal.color = QColor::fromRgbF(float(unit(0, 255)), float(unit(1, 255)), float(unit(2, 255)), float(alpha));
    } else {
        double hue = std::fmod(values[0], 360.0);
        if (hue < 0)
            hue += 360;
        literal.color = QColor::fromHslF(float(hue / 360.0), float(unit(1, 100)), float(unit(2, 100)), float(alpha));
    }
    return literal;
}

inline QByteArray number(double value)
{
    QByteArray text = QByteArray::number(value, 'f', 2);
    while (text.contains('.') && (text.endsWith('0') || text.endsWith('.')))
        text.chop(1);
    return text;
}

} // namespace colordetail

// The colors in a line, left to right (at most `maxCount`).
inline std::vector<ColorLiteral> findColorLiterals(QByteArrayView line, bool digitShortForms = false, size_t maxCount = 64)
{
    using namespace colordetail;
    std::vector<ColorLiteral> found;
    for (qsizetype i = 0; i < line.size() && found.size() < maxCount; ++i) {
        const char c = line[i];
        std::optional<ColorLiteral> literal;
        if (c == '#')
            literal = hexAt(line, i, digitShortForms);
        else if ((lower(c) == 'r' || lower(c) == 'h') && i + 3 < line.size()
                 && ((lower(c) == 'r' && lower(line[i + 1]) == 'g' && lower(line[i + 2]) == 'b')
                     || (lower(c) == 'h' && lower(line[i + 1]) == 's' && lower(line[i + 2]) == 'l')))
            literal = functionAt(line, i);
        if (literal) {
            found.push_back(*literal);
            i = literal->start + literal->length - 1;
        }
    }
    return found;
}

// The color at `offset` (inside it or right after it), if any.
inline std::optional<ColorLiteral> colorLiteralAt(QByteArrayView line, qsizetype offset, bool digitShortForms = true)
{
    for (const ColorLiteral &literal : findColorLiterals(line, digitShortForms))
        if (offset >= literal.start && offset <= literal.start + literal.length)
            return literal;
    return std::nullopt;
}

// `color` in the notation of `like` (hex stays hex in its case and length where possible, rgb
// stays rgb with its separators, hsl stays hsl). An alpha below 255 adds an alpha value.
inline QByteArray formatColorLiteral(const ColorLiteral &like, const QColor &color)
{
    using namespace colordetail;
    const bool alpha = like.alpha || color.alpha() < 255;
    if (like.kind == ColorLiteral::Kind::Hex) {
        const int channels[4] = {color.red(), color.green(), color.blue(), color.alpha()};
        const int count = alpha ? 4 : 3;
        bool shortForm = like.hexDigits <= 4;
        for (int i = 0; i < count && shortForm; ++i)
            shortForm = channels[i] % 17 == 0;
        static const char digits[] = "0123456789abcdef";
        QByteArray out("#");
        for (int i = 0; i < count; ++i) {
            if (shortForm) {
                out += digits[channels[i] / 17];
            } else {
                out += digits[channels[i] >> 4];
                out += digits[channels[i] & 15];
            }
        }
        return like.upper ? out.toUpper() : out;
    }
    const QByteArray separator = like.commas ? QByteArray(", ") : QByteArray(" ");
    const QByteArray alphaPart = alpha ? (like.commas ? separator : QByteArray(" / ")) + number(color.alphaF()) : QByteArray();
    if (like.kind == ColorLiteral::Kind::Rgb) {
        const QByteArray name = alpha && (like.function4 || like.commas) ? "rgba(" : "rgb(";
        return name + QByteArray::number(color.red()) + separator + QByteArray::number(color.green()) + separator
               + QByteArray::number(color.blue()) + alphaPart + ")";
    }
    const QColor hsl = color.toHsl();
    const QByteArray name = alpha && (like.function4 || like.commas) ? "hsla(" : "hsl(";
    return name + QByteArray::number(std::max(0, hsl.hslHue())) + separator + number(hsl.hslSaturationF() * 100) + "%" + separator
           + number(hsl.lightnessF() * 100) + "%" + alphaPart + ")";
}

// A new color in a notation: "hex" (#rrggbb), "HEX" (#RRGGBB), "rgb", "hsl".
inline QByteArray formatColor(const QColor &color, QByteArrayView notation)
{
    ColorLiteral like;
    if (notation == "rgb")
        like.kind = ColorLiteral::Kind::Rgb;
    else if (notation == "hsl")
        like.kind = ColorLiteral::Kind::Hsl;
    like.upper = notation == "HEX";
    return formatColorLiteral(like, color);
}

} // namespace wplus

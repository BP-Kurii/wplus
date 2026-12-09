#pragma once

#include <QByteArray>
#include <QDateTime>
#include <QString>
#include <QStringList>

#include <wplus/TextStatistics.h>

#include <optional>
#include <vector>

namespace wplus::TextTools {

// The functions of the text tools (Tools > Encode/Decode, Generate, Convert), without
// any user interface. Byte functions work on the document's bytes (UTF-8 for Unicode files);
// text functions on decoded text. Decoders return nullopt for input they cannot read.

// ---- encode and decode
QByteArray base64Encode(const QByteArray &bytes);
std::optional<QByteArray> base64Decode(const QByteArray &text); // also base64url, without padding, with line breaks
QByteArray urlEncode(const QByteArray &bytes);                  // RFC 3986: all but A-Z a-z 0-9 - . _ ~
std::optional<QByteArray> urlDecode(const QByteArray &text);    // %XX (and '+' stays '+')
QString htmlEncode(const QString &text);                        // & < > " '
QString htmlDecode(const QString &text);                        // named (common ones), &#123; and &#x7B;
QByteArray quotedPrintableEncode(const QByteArray &bytes);      // RFC 2045, lines of at most 76
std::optional<QByteArray> quotedPrintableDecode(const QByteArray &text);
QString jsonEscape(const QString &text);                        // the inside of a JSON string
std::optional<QString> jsonUnescape(const QString &text);       // surrounding quotes are dropped
QByteArray cEscape(const QByteArray &bytes);                    // \n \t \" \\ ... and \xHH for other control bytes
std::optional<QByteArray> cUnescape(const QByteArray &text);    // also octal \101, \xHH and \uXXXX (as UTF-8)
QString unicodeEscape(const QString &text);                     // every non-ASCII character as \uXXXX (surrogate pairs)
QString unicodeUnescape(const QString &text);                   // \uXXXX, \u{1F600}, \U0001F600

// ---- decoding tools for obfuscated data (Tools > Encode/Decode > Decode Bytes)
QByteArray xorBytes(const QByteArray &data, const QByteArray &key); // the key repeated; an empty key changes nothing
QByteArray rotate(const QByteArray &text, int shift);               // Caesar on A-Z and a-z (ROT13: 13); the rest stays
QByteArray rot47(const QByteArray &text);                           // the printable ASCII characters ! to ~
// A Base64 alphabet: 64 different characters, optionally a 65th as padding (else '=').
bool isBase64Alphabet(const QByteArray &alphabet);
QByteArray standardBase64Alphabet();
QByteArray base64EncodeWith(const QByteArray &bytes, const QByteArray &alphabet);
// White space is skipped and padding may be missing; nullopt for other characters or an invalid alphabet.
std::optional<QByteArray> base64DecodeWith(const QByteArray &text, const QByteArray &alphabet);
// How much `bytes` look like text, 0 to 1 (printable characters, letters, spaces).
double textScore(QByteArrayView bytes);
struct KeyGuess
{
    int key = 0;      // an XOR byte (1-255) or a ROT shift (1-25)
    double score = 0; // textScore of the result
};
// Every single-byte XOR key, best first; with `known`, only keys whose result contains it.
// Looks at the first 64 KB.
std::vector<KeyGuess> guessXorKeys(const QByteArray &data, const QByteArray &known = {});
// Every ROT shift, best first (also with `known`).
std::vector<KeyGuess> guessRotations(const QByteArray &data, const QByteArray &known = {});

// ---- JWT (no signature check)
struct Jwt
{
    QByteArray header;  // as JSON, indented
    QByteArray payload; // as JSON (indented), or the payload's text if it is not JSON
    QString algorithm;  // "alg" of the header
    bool signedToken = false;
    struct Time
    {
        QString claim; // exp, iat, nbf, auth_time
        QDateTime when;
    };
    std::vector<Time> times;
};
std::optional<Jwt> decodeJwt(const QByteArray &token);

// ---- generate
QString uuid(bool upper, bool braces);
struct RandomTextOptions
{
    int length = 20;
    bool lower = true;
    bool upper = true;
    bool digits = true;
    bool symbols = true;
    bool avoidLookAlikes = false; // no 0 O o 1 l I |
};
QString randomText(const RandomTextOptions &options); // cryptographically secure; empty without characters
QString loremIpsum(int paragraphs, const QString &newline);
// The date and time formats of "Insert Date and Time": an id and its text for a moment.
QStringList dateTimeFormats(); // "iso", "isoUtc", "date", "time", "dateTime", "rfc2822", "unix", "unixMs"
QString formatDateTime(const QString &format, const QDateTime &moment, const QString &custom = {}); // format "custom": Qt format

// ---- convert
// "1700000000" -> "2023-11-14T22:13:20Z" (seconds, milliseconds or microseconds), and dates back to seconds.
std::optional<QString> convertUnixTime(const QString &text);
enum class NumberBase { Decimal = 10, Hex = 16, Binary = 2, Octal = 8 };
// Every number in `text` (0x.., 0b.., 0o.., decimal; hex digits without prefix count as hex) in `base`; the rest stays.
std::optional<QString> convertNumbers(const QString &text, NumberBase base);
enum class CaseStyle { Camel, Pascal, Snake, Kebab, Constant };
QString convertCase(const QString &text, CaseStyle style); // each line on its own
QStringList splitWords(const QString &identifier);           // "parseHTTPRequest_v2" -> parse, HTTP, Request, v2

// ---- text statistics: wplus/TextStatistics.h (shared with the status bar)
using wplus::TextStatistics;
using wplus::countText;

} // namespace wplus::TextTools

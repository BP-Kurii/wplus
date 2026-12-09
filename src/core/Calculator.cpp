#include "Calculator.h"

#include <QCoreApplication>
#include <QLocale>
#include <QRegularExpression>

#include <cmath>

namespace wplus::Calculator {

namespace {

QString tr(const char *text)
{
    return QCoreApplication::translate("wplus::Calculator", text);
}

QString declaration(const QString &name, const TemplateValue &value)
{
    switch (value.kind) {
    case TemplateValue::Kind::Int:
        return value.isUnsigned
                   ? QStringLiteral("local uint64 %1 = 0x%2;\n").arg(name, QString::number(quint64(value.i), 16))
                   : QStringLiteral("local int64 %1 = (int64)0x%2;\n").arg(name, QString::number(quint64(value.i), 16));
    case TemplateValue::Kind::Float:
        if (!std::isfinite(value.f))
            return {};
        return QStringLiteral("local double %1 = %2;\n").arg(name, QString::number(value.f, 'g', QLocale::FloatingPointShortest));
    case TemplateValue::Kind::String: {
        QString text;
        for (const char c : value.s) {
            if (c == '"' || c == '\\')
                text += QLatin1Char('\\');
            if (quint8(c) < 0x20 || quint8(c) >= 0x7F)
                text += QStringLiteral("\\x%1").arg(quint8(c), 2, 16, QLatin1Char('0'));
            else
                text += QLatin1Char(c);
        }
        return QStringLiteral("local string %1 = \"%2\";\n").arg(name, text);
    }
    case TemplateValue::Kind::None:
        break;
    }
    return {};
}

} // namespace

Result evaluate(const QString &text, const Context &context)
{
    Result result;
    QString expression = text.trimmed();
    if (expression.isEmpty()) {
        result.error = tr("Type an expression.");
        return result;
    }
    // "name = expression" keeps the value as a variable (no `local` needed).
    static const QRegularExpression assignment(QStringLiteral("^([A-Za-z_]\\w*)\\s*=(?!=)\\s*([^;]+)$"));
    if (const QRegularExpressionMatch match = assignment.match(expression); match.hasMatch()) {
        result.assignedTo = match.captured(1);
        expression = match.captured(2);
    }
    // Assembler style hex: 1F40h, 0FFh (outside strings, which a calculator rarely has).
    static const QRegularExpression hexSuffix(QStringLiteral("\\b([0-9][0-9A-Fa-f]*)[hH]\\b"));
    expression.replace(hexSuffix, QStringLiteral("0x\\1"));
    QString source;
    for (auto it = context.variables.begin(); it != context.variables.end(); ++it) {
        if (it.key() != result.assignedTo || expression.contains(it.key()))
            source += declaration(it.key(), it.value());
    }
    source += expression;
    if (!expression.endsWith(QLatin1Char(';')) && !expression.endsWith(QLatin1Char('}')))
        source += QLatin1Char(';');
    BinaryTemplate::ParseError parseError;
    const auto program = BinaryTemplate::parse(source, QStringLiteral("calculator"), {}, &parseError);
    if (!program) {
        result.error = parseError.message;
        return result;
    }
    TemplateRunOptions options;
    options.lastValue = true;
    options.maxSteps = 1'000'000;
    options.bigEndian = context.bigEndian;
    const std::atomic_bool cancelled = false;
    const BinaryTemplate::Reader read = context.read ? context.read : [](qint64, qint64) { return QByteArray(); };
    const TemplateResult run = program->run(context.read ? context.size : 0, read, cancelled, options);
    result.output = run.output;
    if (!run.error.isEmpty()) {
        result.error = run.error;
        return result;
    }
    result.value = run.last;
    if (result.value.kind == TemplateValue::Kind::None && result.output.isEmpty())
        result.error = tr("The expression has no value.");
    return result;
}

quint64 truncated(const TemplateValue &value, int bits)
{
    quint64 v = 0;
    if (value.kind == TemplateValue::Kind::Int)
        v = quint64(value.i);
    else if (value.kind == TemplateValue::Kind::Float && std::isfinite(value.f))
        v = value.f < 0 ? quint64(qint64(std::max(value.f, -9.2e18))) : quint64(std::min(value.f, 1.8e19));
    return bits >= 64 ? v : v & ((quint64(1) << bits) - 1);
}

QString toText(quint64 bits, int base, int width, bool isSigned)
{
    if (width < 64)
        bits &= (quint64(1) << width) - 1;
    switch (base) {
    case 16:
        return QString::number(bits, 16).toUpper();
    case 8:
        return QString::number(bits, 8);
    case 2: {
        QString digits = QString::number(bits, 2);
        digits = digits.rightJustified(((digits.size() + 3) / 4) * 4, QLatin1Char('0'));
        QString grouped;
        for (int i = 0; i < digits.size(); i += 4)
            grouped += (i ? QStringLiteral(" ") : QString()) + digits.mid(i, 4);
        return grouped;
    }
    default:
        if (isSigned && width < 64 && (bits >> (width - 1)) & 1)
            return QString::number(qint64(bits | ~((quint64(1) << width) - 1)));
        return isSigned ? QString::number(qint64(bits)) : QString::number(bits);
    }
}

QString characters(quint64 bits, int width)
{
    QString text;
    for (int shift = width - 8; shift >= 0; shift -= 8) {
        const quint8 c = quint8(bits >> shift);
        text += c >= 0x20 && c < 0x7F ? QChar(c) : QChar(u'.');
    }
    return text;
}

QByteArray bytes(quint64 bits, int width, bool bigEndian)
{
    const int count = width / 8;
    QByteArray out(count, '\0');
    for (int i = 0; i < count; ++i)
        out[bigEndian ? count - 1 - i : i] = char(bits >> (8 * i));
    return out;
}

QString plainText(const TemplateValue &value, bool hex)
{
    switch (value.kind) {
    case TemplateValue::Kind::Int:
        if (hex)
            return QStringLiteral("0x") + QString::number(quint64(value.i), 16).toUpper();
        return value.isUnsigned ? QString::number(quint64(value.i)) : QString::number(value.i);
    case TemplateValue::Kind::Float:
        return QString::number(value.f, 'g', QLocale::FloatingPointShortest);
    case TemplateValue::Kind::String:
        return QString::fromLatin1(value.s);
    case TemplateValue::Kind::None:
        break;
    }
    return {};
}

} // namespace wplus::Calculator

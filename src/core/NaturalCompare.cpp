#include "NaturalCompare.h"

#include <QCollator>

namespace wplus {

namespace {

QStringView withoutLeadingZeros(QStringView digits)
{
    while (digits.size() > 1 && digits.front() == QLatin1Char('0'))
        digits = digits.mid(1);
    return digits;
}

int sign(int value)
{
    return value < 0 ? -1 : value > 0 ? 1 : 0;
}

} // namespace

int naturalCompare(QStringView a, QStringView b, const QCollator &collator)
{
    qsizetype i = 0;
    qsizetype j = 0;
    while (i < a.size() && j < b.size()) {
        const bool digitA = a.at(i).isDigit();
        const bool digitB = b.at(j).isDigit();
        qsizetype endA = i;
        qsizetype endB = j;
        while (endA < a.size() && a.at(endA).isDigit() == digitA)
            ++endA;
        while (endB < b.size() && b.at(endB).isDigit() == digitB)
            ++endB;
        if (digitA && digitB) {
            const QStringView x = withoutLeadingZeros(a.mid(i, endA - i));
            const QStringView y = withoutLeadingZeros(b.mid(j, endB - j));
            if (x.size() != y.size())
                return x.size() < y.size() ? -1 : 1;
            if (const int c = x.compare(y))
                return sign(c);
        } else if (digitA != digitB) {
            return digitA ? -1 : 1;
        } else if (const int c = collator.compare(a.mid(i, endA - i), b.mid(j, endB - j))) {
            return sign(c);
        }
        i = endA;
        j = endB;
    }
    if (i < a.size() || j < b.size())
        return i < a.size() ? 1 : -1;
    return sign(collator.compare(a, b));
}

} // namespace wplus

#include "BinaryFormats.h"
#include "RegionBuilder.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QFileInfo>
#include <QTimeZone>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSet>

#include <algorithm>
#include <cmath>
#include <limits>
#include <cstring>
#include <optional>

#include <QScopeGuard>

namespace wplus::binary {

namespace {

// A float field as a number for expressions: NaN is 0, values beyond qint64 are its limits
// (converting them directly is undefined).
qint64 toInteger(double value)
{
    if (std::isnan(value))
        return 0;
    if (value >= 9223372036854775807.0)
        return std::numeric_limits<qint64>::max();
    if (value <= -9223372036854775808.0)
        return std::numeric_limits<qint64>::min();
    return qint64(value);
}

constexpr int kMaxDepth = 160; // nested structures (ASN.1, MP4 boxes) cost several levels each
constexpr qint64 kMaxRepeats = 100000;
constexpr qint64 kMinSteps = 20000; // items run per file (at least; else one per byte): wrong counts in foreign data cannot explode
constexpr int kMaxArrayFields = 64; // longer arrays become one field

std::optional<BinaryCategory> categoryFrom(const QString &name)
{
    static const QHash<QString, BinaryCategory> names{
        {QStringLiteral("signature"), BinaryCategory::Signature}, {QStringLiteral("header"), BinaryCategory::Header},
        {QStringLiteral("metadata"), BinaryCategory::Metadata},   {QStringLiteral("index"), BinaryCategory::Index},
        {QStringLiteral("data"), BinaryCategory::Data},           {QStringLiteral("text"), BinaryCategory::Text},
        {QStringLiteral("padding"), BinaryCategory::Padding},     {QStringLiteral("other"), BinaryCategory::Other}};
    if (const auto it = names.find(name.toLower()); it != names.end())
        return *it;
    return std::nullopt;
}

struct Value
{
    qint64 number = 0;
    QString text;    // char, cstring and utf16 fields
    QString meaning; // from "enum"
    bool isText = false;
    // An integer field: where it is, so a size taken from it can be changed (BinaryTextEditing).
    qint64 at = -1;
    int width = 0;
    bool big = false;
    bool isSigned = false;
    QString key() const { return isText ? text : QString::number(number); } // for switch and categoryBy
};

// Editing a text field: the field to find and what the walk learns about it.
struct TextTarget
{
    qint64 start = -1;
    bool found = false;
    QString base;      // its type ("ufstring", "cstring", ...)
    bool big = false;
    qint64 length = 0; // its bytes
    std::vector<Value> sizes; // the size fields of the sections around it (inner first)
    QString error;            // a section around it whose size cannot follow
};

// Naming a part (game profiles): the innermost "labelBy" section around an offset.
struct LabelProbe
{
    qint64 offset = -1;
    bool found = false;
    QString path;  // "PlayerStats.Ammo": the keys of the labelBy sections around it, outermost first
    QString key;   // "Ammo"
    QString label; // its name in the profile, if it has one
};

// The meaning of a value in an "enum" object: text values by their text, numbers by keys
// in decimal or 0x hex.
QString enumMeaning(const QJsonObject &names, qint64 number, const QString *text)
{
    if (names.isEmpty())
        return {};
    if (text)
        return names.value(*text).toString();
    for (auto it = names.begin(); it != names.end(); ++it) {
        bool ok = false;
        const QString key = it.key();
        const qint64 value = key.startsWith(QStringLiteral("0x"), Qt::CaseInsensitive) ? key.mid(2).toLongLong(&ok, 16) : key.toLongLong(&ok);
        if (ok && value == number)
            return it.value().toString();
    }
    return {};
}

// Runs a description over a file.
class Interpreter
{
public:
    Interpreter(RegionBuilder &builder, bool bigEndian, const QJsonObject &types)
        : b(builder)
        , m_big(bigEndian)
        , m_types(types)
        , m_maxSteps(std::max(kMinSteps, builder.size()))
    {
    }

    // An expression over the file alone (detection).
    qint64 condition(const QJsonValue &expression) const { return eval(expression, 0, b.size()).value_or(0); }

    // Look for a text field and the sizes around it instead of keeping parts.
    void setTarget(TextTarget *target)
    {
        m_target = target;
        m_focus = target ? target->start : -1;
    }
    void setProbe(LabelProbe *probe)
    {
        m_probe = probe;
        m_focus = probe ? probe->offset : -1;
    }
    // The game profiles; the first whose "match" fits the file is used.
    void setProfiles(std::shared_ptr<const std::vector<FormatProfile>> profiles) { m_profiles = std::move(profiles); }
    // The value of an id after the walk (e.g. the save game class for a new profile).
    std::optional<Value> idValue(const QString &id) const
    {
        const auto it = m_ids.constFind(id);
        return it == m_ids.cend() ? std::nullopt : std::optional<Value>(*it);
    }
    const FormatProfile *chosenProfile() { return profile(); }
    // Where the parts stopped because there were as many as allowed (the file's size if not).
    qint64 windowEnd() const { return m_windowEnd; }
    // Marks [at, end) of a section (or the top level, -1) as not analyzed.
    void notAnalyzed(qint64 at, qint64 end, int parent)
    {
        b.markerField(QStringLiteral("Not analyzed yet (more than %1 parts; analyzed when you go there)").arg(RegionBuilder::kMaxRegions),
                      at, end - at, parent);
        m_windowEnd = std::min(m_windowEnd, at);
    }

    void items(const QJsonArray &list, qint64 &pos, qint64 limit, int parent)
    {
        if (++m_depth > kMaxDepth) {
            --m_depth;
            return;
        }
        for (const QJsonValue &value : list) {
            if (stopped() || m_steps > m_maxSteps || pos > limit)
                break;
            item(value.toObject(), pos, limit, parent);
        }
        --m_depth;
    }

private:
    // {"use": "box", ...}: the named structure, with the item's own keys on top.
    QJsonObject resolved(const QJsonObject &o) const
    {
        QJsonObject merged = m_types.value(o.value(QLatin1String("use")).toString()).toObject();
        for (auto it = o.begin(); it != o.end(); ++it)
            if (it.key() != QLatin1String("use"))
                merged.insert(it.key(), it.value());
        return merged;
    }

    void item(const QJsonObject &input, qint64 &pos, qint64 limit, int parent)
    {
        // Steps before the window (or on the way to a field to edit) have a budget of their own
        //: the parts kept still get theirs.
        if (b.keeps(pos) && m_focus < 0 ? ++m_steps > m_maxSteps : ++m_skipSteps > 4 * m_maxSteps) {
            m_steps = std::max(m_steps, m_maxSteps + 1); // stop everything
            return;
        }
        if (++m_depth > kMaxDepth) {
            --m_depth;
            return;
        }
        const QJsonObject o = input.contains(QLatin1String("use")) && !input.contains(QLatin1String("repeat")) ? resolved(input) : input;
        // "local": ids that belong to this item (a type's own values, e.g. the struct name of a
        // nested property); afterwards they have their values from before again, so a nested
        // part does not change what the enclosing one goes on reading with.
        std::vector<std::pair<QString, std::optional<Value>>> saved;
        if (const auto local = o.constFind(QLatin1String("local")); local != o.constEnd()) { // rare: no lookup cost otherwise
            for (const QJsonValue &id : local->toArray()) {
                const auto it = m_ids.constFind(id.toString());
                saved.emplace_back(id.toString(), it == m_ids.cend() ? std::nullopt : std::optional<Value>(*it));
            }
        }
        if (o.contains(QLatin1String("repeat"))) {
            repeat(o, pos, limit, parent);
        } else if (o.contains(QLatin1String("field"))) {
            field(o, pos, limit, parent);
        } else if (o.contains(QLatin1String("read"))) {
            // A value from elsewhere (a name in a string table): no region, only the id.
            const std::optional<qint64> at = eval(o.value(QLatin1String("at")), pos, limit);
            if (at && *at >= 0 && *at < b.size()) {
                QJsonObject hidden = o;
                hidden.insert(QLatin1String("field"), o.value(QLatin1String("read")));
                hidden.insert(QLatin1String("hidden"), true);
                qint64 there = *at;
                field(hidden, there, b.size(), parent);
            }
        } else if (o.contains(QLatin1String("switch"))) {
            const Value key = m_ids.value(o.value(QLatin1String("switch")).toString());
            const QString name = key.key();
            const QJsonObject cases = o.value(QLatin1String("cases")).toObject();
            QJsonValue chosen(QJsonValue::Undefined);
            // "profile": a table of the game's profile with structures of its own.
            if (const auto table = o.constFind(QLatin1String("profile")); table != o.constEnd())
                if (const FormatProfile *own = profile())
                    if (const QJsonValue items = own->tables.value(table->toString()).toObject().value(name); items.isArray())
                        chosen = items;
            if (chosen.isUndefined())
                chosen = cases.value(name);
            if (chosen.isUndefined()) { // "T*" matches every value that starts with T
                qsizetype best = -1;
                for (auto it = cases.begin(); it != cases.end(); ++it) {
                    const QString pattern = it.key();
                    if (pattern.endsWith(QLatin1Char('*')) && name.startsWith(pattern.chopped(1)) && pattern.size() > best) {
                        best = pattern.size();
                        chosen = it.value();
                    }
                }
            }
            if (chosen.isUndefined())
                chosen = cases.value(QLatin1String("default"));
            items(chosen.toArray(), pos, limit, parent);
        } else if (o.contains(QLatin1String("let"))) {
            // A computed value, optionally looked up in "map" (with "default").
            const std::optional<qint64> computed = eval(o.value(QLatin1String("value")), pos, limit);
            Value value;
            value.number = computed.value_or(0);
            const QJsonObject map = o.value(QLatin1String("map")).toObject();
            if (!map.isEmpty()) {
                const QJsonValue mapped = map.value(QString::number(value.number));
                const QJsonValue chosen = mapped.isUndefined() ? o.value(QLatin1String("default")) : mapped;
                if (chosen.isString()) { // a text: usable in names ("{kind}") and switches
                    value.text = chosen.toString();
                    value.meaning = value.text;
                    value.isText = true;
                } else {
                    value.number = qint64(chosen.toDouble());
                }
            } else if (const auto source = m_ids.constFind(o.value(QLatin1String("value")).toString()); source != m_ids.cend()) {
                // A copy of a field ("structSize" = "propertySize"): a size taken from it still
                // knows its field.
                value.at = source->at;
                value.width = source->width;
                value.big = source->big;
                value.isSigned = source->isSigned;
            }
            remember(o.value(QLatin1String("let")).toString(), value, parent);
        } else if (o.contains(QLatin1String("inspect"))) {
            // Rows for the data inspector of the enclosing section, made at its end like its name.
            if (parent >= 0)
                for (const QJsonValue &row : o.value(QLatin1String("inspect")).toArray())
                    m_inspect[parent].push_back({row.toArray().at(0).toString(), row.toArray().at(1).toString()});
        } else if (o.contains(QLatin1String("rename"))) {
            // The name of the enclosing section, once its kind is known.
            if (parent >= 0)
                m_renames.insert(parent, o.value(QLatin1String("rename")).toString());
        } else if (o.contains(QLatin1String("if"))) {
            if (eval(o.value(QLatin1String("if")), pos, limit).value_or(0) != 0)
                items(o.value(QLatin1String("items")).toArray(), pos, limit, parent);
            else if (o.contains(QLatin1String("else")))
                items(o.value(QLatin1String("else")).toArray(), pos, limit, parent);
        } else if (o.contains(QLatin1String("section"))) {
            section(o, pos, limit, parent);
        } else if (o.contains(QLatin1String("items"))) {
            items(o.value(QLatin1String("items")).toArray(), pos, limit, parent);
        }
        for (const auto &[id, value] : saved) {
            if (value)
                m_ids.insert(id, *value);
            else
                m_ids.remove(id);
        }
        --m_depth;
    }

    // A section (or a structure) again and again: a number of times, to the end, while or
    // until a condition holds.
    void repeat(const QJsonObject &o, qint64 &pos, qint64 limit, int parent)
    {
        const QJsonValue times = o.value(QLatin1String("repeat"));
        const bool toEnd = times.isString()
                           && (times.toString() == QLatin1String("toEnd") || times.toString() == QLatin1String("end")
                               || times.toString() == QLatin1String("while"));
        // At most kMaxRepeats records are kept; those before the window do not count.
        const qint64 count = toEnd ? std::numeric_limits<qint64>::max() : eval(times, pos, limit).value_or(0);
        qint64 kept = 0;
        const qint64 align = std::max<qint64>(1, o.value(QLatin1String("align")).toInt(1));
        QJsonObject one = o;
        for (const char *key : {"repeat", "while", "until", "align"})
            one.remove(QLatin1String(key));
        const bool inline_ = !one.contains(QLatin1String("section")) && !one.contains(QLatin1String("use"));
        // "index" counts this repeat; an enclosing repeat gets its own back afterwards.
        const auto outer = m_ids.constFind(QStringLiteral("index"));
        const std::optional<Value> outerIndex = outer == m_ids.cend() ? std::nullopt : std::optional<Value>(*outer);
        const auto restoreIndex = qScopeGuard([&] {
            if (outerIndex)
                m_ids.insert(QStringLiteral("index"), *outerIndex);
            else
                m_ids.remove(QStringLiteral("index"));
        });
        for (qint64 n = 0; n < count && kept < kMaxRepeats && pos < limit && !stopped() && m_steps <= m_maxSteps; ++n) {
            if (b.keeps(pos) && m_focus < 0)
                ++kept;
            m_ids.insert(QStringLiteral("index"), Value{n, {}, {}, false});
            if (o.contains(QLatin1String("while")) && eval(o.value(QLatin1String("while")), pos, limit).value_or(0) == 0)
                break;
            const qint64 before = pos;
            if (inline_)
                items(one.value(QLatin1String("items")).toArray(), pos, limit, parent);
            else
                item(one, pos, limit, parent);
            if (align > 1)
                pos = std::min(limit, (pos + align - 1) / align * align);
            if (o.contains(QLatin1String("until")) && eval(o.value(QLatin1String("until")), pos, limit).value_or(1) != 0)
                break;
            if (pos <= before && !one.contains(QLatin1String("return")))
                break; // nothing was read: stop instead of looping
        }
    }

    void section(const QJsonObject &o, qint64 &pos, qint64 limit, int parent)
    {
        const bool jump = o.contains(QLatin1String("offset"));
        const std::optional<qint64> start = jump ? eval(o.value(QLatin1String("offset")), pos, limit) : std::optional<qint64>(pos);
        if (!start || *start < 0 || *start >= b.size())
            return;
        if (jump)
            limit = b.size();
        // The byte order of the section's fields, e.g. from a header field (ELF, TIFF).
        const bool savedBig = m_big;
        if (o.contains(QLatin1String("bigEndian")))
            m_big = eval(o.value(QLatin1String("bigEndian")), *start, limit).value_or(m_big ? 1 : 0) != 0;
        const QJsonValue sizeValue = o.value(QLatin1String("size"));
        const QJsonValue endValue = o.value(QLatin1String("end"));
        std::optional<qint64> size = !sizeValue.isUndefined() ? eval(sizeValue, *start, limit)
                                     : !endValue.isUndefined() ? [&]() -> std::optional<qint64> {
                                           const std::optional<qint64> end = eval(endValue, *start, limit);
                                           return end ? std::optional<qint64>(qint64(quint64(*end) - quint64(*start))) : std::nullopt;
                                       }()
                                                               : std::nullopt;
        // The size comes from the file: never let start + size wrap around.
        const qint64 innerLimit = size ? std::min(limit, *start + std::clamp<qint64>(*size, 0, std::max<qint64>(0, limit - *start))) : limit;
        // "opaque": what it reads is not needed after it, so a section of known size that lies
        // before the window (or does not hold the field to edit) is jumped over.
        if (size && o.value(QLatin1String("opaque")).toBool()
            && (m_focus >= 0 ? !(m_focus >= *start && m_focus < innerLimit) : innerLimit <= b.from())) {
            m_big = savedBig;
            if (!(jump && o.value(QLatin1String("return")).toBool()))
                pos = std::max(innerLimit, *start);
            return;
        }
        BinaryCategory category = categoryFrom(o.value(QLatin1String("category")).toString())
                                      .value_or(parent >= 0 ? m_categories.value(parent, BinaryCategory::Other)
                                                            : BinaryCategory::Other);
        // "root": a part elsewhere in the file belongs to the top level, not to this section.
        const int owner = o.value(QLatin1String("root")).toBool() ? -1 : parent;
        const int index = b.section(o.value(QLatin1String("section")).toString(), category, *start, *start, owner);
        m_categories.insert(index, category);
        {
            Open open;
            open.index = index;
            open.labelBy = o.value(QLatin1String("labelBy")).toString();
            // Whether its size is given, and by which field (a size that is a field's id).
            const QString sizeText = sizeValue.toString().trimmed();
            const QString endText = endValue.toString().trimmed();
            open.sized = (!sizeValue.isUndefined() && sizeText != QLatin1String("rest")) || (!endValue.isUndefined() && endText != QLatin1String("end"));
            if (sizeValue.isString() && m_ids.contains(sizeText)) {
                open.sizeId = sizeText;
                open.sizeField = m_ids.value(sizeText);
            }
            m_open.push_back(open);
        }
        qint64 at = *start;
        items(o.value(QLatin1String("items")).toArray(), at, innerLimit, index);
        if (m_halt)
            return; // the target is found: nothing else is needed
        if (!size && !sizeValue.isUndefined())
            size = eval(sizeValue, *start, limit); // it may use a field of the section itself
        const qint64 end = std::min(limit, size ? *start + std::clamp<qint64>(*size, 0, std::max<qint64>(0, limit - *start)) : at);
        // A part the game's profile can name: the keys of the labelBy sections around it.
        QString labelPath, labelKey;
        if (!m_open.back().labelBy.isEmpty()) {
            QStringList keys;
            for (const Open &around : m_open)
                if (!around.labelBy.isEmpty())
                    if (const QString key = lookup(around.index, around.labelBy).key().trimmed(); !key.isEmpty())
                        keys << key;
            labelKey = lookup(index, m_open.back().labelBy).key().trimmed();
            if (!labelKey.isEmpty())
                labelPath = keys.join(QLatin1Char('.'));
        }
        m_open.pop_back();
        if (m_probe && !m_probe->found && !labelPath.isEmpty() && m_probe->offset >= *start && m_probe->offset < std::max(end, *start + 1)) {
            m_probe->found = true;
            m_probe->path = labelPath;
            m_probe->key = labelKey;
            m_probe->label = labelFor(labelPath, labelKey);
            m_halt = true;
            m_big = savedBig;
            return;
        }
        if (b.beforeWindow(index, std::max(end, *start))) {
            // Before the window: read for its values only, not kept.
            m_renames.remove(index);
            m_inspect.remove(index);
            m_local.remove(index);
            b.dropSection(index);
            m_big = savedBig;
            if (!(jump && o.value(QLatin1String("return")).toBool()))
                pos = std::max(end, *start);
            return;
        }
        if (at < end && b.full()) // not unknown bytes: reading stopped at the limit of parts
            notAnalyzed(at, end, index);
        else if (at < end && o.contains(QLatin1String("rest")))
            b.bytesField(o.value(QLatin1String("rest")).toString(), at, end - at, index);
        b.setEnd(index, std::max(end, *start));
        QString name = substitute(m_renames.contains(index) ? m_renames.take(index) : o.value(QLatin1String("section")).toString(), index);
        std::vector<std::pair<QString, QString>> details;
        const QString label = labelPath.isEmpty() ? QString() : labelFor(labelPath, labelKey);
        if (!label.isEmpty()) { // the game's name for it first: "Munition · Ammo: IntProperty"
            name = label + QStringLiteral(" \u00B7 ") + name;
            details.emplace_back(QStringLiteral("Label"), label);
        }
        b.setName(index, name);
        if (const auto rows = m_inspect.find(index); rows != m_inspect.end()) {
            for (const auto &[row, value] : *rows)
                if (allKnown(value, index)) // a row whose value this part has not read is left out
                    details.emplace_back(row, substitute(value, index));
            m_inspect.erase(rows);
        }
        if (!details.empty())
            b.setDetails(index, std::move(details));
        if (o.contains(QLatin1String("categoryBy"))) {
            const QJsonObject by = o.value(QLatin1String("categoryBy")).toObject();
            const Value key = lookup(index, by.value(QLatin1String("id")).toString());
            const QString keyText = key.key();
            const QJsonObject map = by.value(QLatin1String("map")).toObject();
            const QString chosen = map.contains(keyText) ? map.value(keyText).toString() : by.value(QLatin1String("default")).toString();
            if (const auto c = categoryFrom(chosen)) {
                b.setCategory(index, *c);
                m_categories.insert(index, *c);
            }
        }
        m_local.remove(index);
        m_big = savedBig;
        // "return": the section was visited at an offset; reading goes on where it was.
        if (!(jump && o.value(QLatin1String("return")).toBool()))
            pos = std::max(end, *start);
    }

    // Numbers as dates and in other forms ("show").
    static QString shownNumber(quint64 raw, qint64 number, const QString &show, const QString &plain)
    {
        const auto date = [](const QDateTime &t) {
            return t.isValid() ? t.toString(Qt::ISODate) : QStringLiteral("?");
        };
        if (show == QLatin1String("hex"))
            return QStringLiteral("0x") + QString::number(raw, 16).toUpper();
        if (show == QLatin1String("unix"))
            return date(QDateTime::fromSecsSinceEpoch(number, QTimeZone::UTC)) + QStringLiteral(" (") + QString::number(number) + QLatin1Char(')');
        if (show == QLatin1String("mac")) // seconds since 1904 (MP4, TrueType)
            return number < std::numeric_limits<qint64>::min() + 2082844800LL // from the file: no overflow
                       ? QStringLiteral("?")
                       : date(QDateTime::fromSecsSinceEpoch(number - 2082844800LL, QTimeZone::UTC));
        if (show == QLatin1String("filetime")) { // 100 ns since 1601 (Windows)
            if (raw == 0)
                return QStringLiteral("0");
            return date(QDateTime::fromMSecsSinceEpoch(qint64(raw / 10000) - 11644473600000LL, QTimeZone::UTC));
        }
        if (show == QLatin1String("dostime")) { // time in the low, date in the high 16 bits (ZIP)
            const int time = int(raw & 0xFFFF);
            const int day = int((raw >> 16) & 0xFFFF);
            const QDate d(1980 + (day >> 9), (day >> 5) & 15, day & 31);
            const QTime t((time >> 11) & 31, (time >> 5) & 63, (time & 31) * 2);
            return d.isValid() && t.isValid() ? QDateTime(d, t).toString(Qt::ISODate) : plain;
        }
        if (show == QLatin1String("fourcc")) {
            QString text;
            for (int i = 3; i >= 0; --i) {
                const char c = char((raw >> (8 * i)) & 0xFF);
                text += c >= 0x20 && c < 0x7F ? QChar(c) : QChar(0xB7);
            }
            return text + QStringLiteral(" (") + plain + QLatin1Char(')');
        }
        return plain;
    }

    void field(const QJsonObject &o, qint64 &pos, qint64 limit, int parent)
    {
        static const QRegularExpression typePattern(QStringLiteral(
            "^(u8|u16|u24|u32|u64|i8|i16|i32|i64|f32|f64|char|utf8|bytes|cstring|cstring16|utf16|uleb128|sleb128|vint|ebmlid|"
            "asn1len|octal|pstring|pstring16|lstring32|ufstring|guid|uvar|vlq|zigzag)(le|be)?(?:\\[(.+)\\])?$"));
        const QString name = o.value(QLatin1String("field")).toString();
        const QString typeText = o.value(QLatin1String("type")).toString(QStringLiteral("u8"));
        // Each type text is parsed once per analysis (the same ones come for every record).
        auto parsed = m_typeCache.constFind(typeText);
        if (parsed == m_typeCache.cend()) {
            const auto m = typePattern.match(typeText);
            parsed = m_typeCache.insert(typeText, m.hasMatch() ? ParsedType{true, m.captured(1), m.captured(2), m.captured(3)} : ParsedType{});
        }
        const ParsedType match = *parsed;
        if (!match.valid || pos >= limit)
            return;
        const QString &base = match.base;
        bool big = m_big;
        if (match.order == QLatin1String("be"))
            big = true;
        else if (match.order == QLatin1String("le"))
            big = false;
        // Before the window or while looking for a field to edit, values are read for
        // what follows, but nothing is shown: their texts are not made.
        const bool quiet = m_focus >= 0 || !b.keeps(pos);
        const bool isSigned = base.startsWith(QLatin1Char('i'));
        const bool isInteger = (base.startsWith(QLatin1Char('u')) && base != QLatin1String("utf8") && base != QLatin1String("utf16")
                                && base != QLatin1String("uleb128") && base != QLatin1String("ufstring") && base != QLatin1String("uvar"))
                               || isSigned;
        const int width = isInteger ? base.mid(1).toInt() / 8 : base == QLatin1String("f32") ? 4 : base == QLatin1String("f64") ? 8 : 1;
        const QString show = o.value(QLatin1String("show")).toString();
        const bool hidden = o.value(QLatin1String("hidden")).toBool();

        Value value;
        qint64 length = 0;
        QString shown;
        QString type;
        const auto textOf = [](const QByteArray &data) {
            QString text;
            for (const char c : data)
                text += quint8(c) >= 0x20 && quint8(c) < 0x7F ? QChar(c) : QChar(0xB7);
            return text;
        };
        const auto utf16 = [&](const QByteArray &data, bool bigEndian) {
            QString text;
            for (qsizetype i = 0; i + 1 < data.size(); i += 2) {
                const char16_t unit = char16_t(bigEndian ? (quint8(data[i]) << 8) | quint8(data[i + 1])
                                                         : (quint8(data[i + 1]) << 8) | quint8(data[i]));
                if (unit == 0)
                    break;
                text += QChar(unit);
            }
            return text;
        };
        if (isInteger || base.startsWith(QLatin1Char('f'))) {
            const qint64 count = o.contains(QLatin1String("count")) ? eval(o.value(QLatin1String("count")), pos, limit).value_or(0) : 1;
            if (count <= 0)
                return;
            if (count > 1 && count <= kMaxArrayFields) { // an array: one field each
                for (qint64 i = 0; i < count && pos + width <= limit; ++i) {
                    QJsonObject element = o;
                    element.remove(QLatin1String("count"));
                    element.insert(QLatin1String("field"), QStringLiteral("%1[%2]").arg(name).arg(i));
                    field(element, pos, limit, parent);
                }
                return;
            }
            length = qint64(width) * count;
            type = isInteger ? RegionBuilder::typeName(width, big, isSigned) : (width == 4 ? QStringLiteral("Float32") : QStringLiteral("Float64")) + (big ? QStringLiteral(" BE") : QStringLiteral(" LE"));
            if (count > 1) {
                type += QStringLiteral("[%1]").arg(count);
                QStringList values;
                for (qint64 i = 0; i < std::min<qint64>(count, 8); ++i)
                    values << QString::number(b.number(pos + i * width, width, big));
                shown = values.join(QStringLiteral(", ")) + QStringLiteral(", …");
            } else {
                const quint64 raw = b.number(pos, width, big);
                if (isInteger) {
                    const int shift = 64 - 8 * width;
                    value.number = isSigned ? (qint64(raw << shift) >> shift) : qint64(raw);
                    value.at = pos;
                    value.width = width;
                    value.big = big;
                    value.isSigned = isSigned;
                    value.meaning = enumMeaning(o.value(QLatin1String("enum")).toObject(), value.number, nullptr);
                    if (!quiet) {
                        shown = shownNumber(raw, value.number, show, RegionBuilder::numberText(raw, width, isSigned));
                        if (!value.meaning.isEmpty())
                            shown += QStringLiteral(" = ") + value.meaning;
                    }
                } else if (width == 4) {
                    const quint32 bits = quint32(raw);
                    float f;
                    std::memcpy(&f, &bits, 4);
                    if (!quiet)
                        shown = QString::number(f, 'g', 9);
                    value.number = toInteger(f);
                } else {
                    double d;
                    std::memcpy(&d, &raw, 8);
                    if (!quiet)
                        shown = QString::number(d, 'g', 17);
                    value.number = toInteger(d);
                }
            }
        } else if (base == QLatin1String("uvar")) {
            // An unsigned number of N bytes (1 to 8), N from an expression (EBML values).
            const std::optional<qint64> count = eval(QJsonValue(match.count), pos, limit);
            if (!count || *count <= 0)
                return;
            const int n = int(std::min<qint64>(*count, 8));
            length = *count;
            const quint64 raw = b.number(pos, n, big);
            value.number = qint64(raw);
            shown = shownNumber(raw, value.number, show, RegionBuilder::numberText(raw, n, false));
            value.meaning = enumMeaning(o.value(QLatin1String("enum")).toObject(), value.number, nullptr);
            if (!value.meaning.isEmpty())
                shown += QStringLiteral(" = ") + value.meaning;
            type = RegionBuilder::typeName(n, big, false);
        } else if (base == QLatin1String("vlq")) {
            // 7 bits per byte, high first (MIDI delta times).
            const QByteArray data = b.bytes(pos, std::min<qint64>(limit - pos, 9));
            quint64 raw = 0;
            qsizetype i = 0;
            for (; i < data.size(); ++i) {
                raw = (raw << 7) | (quint8(data[i]) & 0x7F);
                if (!(quint8(data[i]) & 0x80))
                    break;
            }
            length = std::min<qsizetype>(i + 1, data.size());
            value.number = qint64(raw);
            shown = QString::number(raw);
            type = QStringLiteral("VLQ");
        } else if (base == QLatin1String("uleb128") || base == QLatin1String("sleb128") || base == QLatin1String("zigzag")) {
            // 7 bits per byte, low first; the top bit says another byte follows (WebAssembly, DEX).
            const QByteArray data = b.bytes(pos, std::min<qint64>(limit - pos, 10));
            quint64 raw = 0;
            int shift = 0;
            qsizetype i = 0;
            for (; i < data.size(); ++i) {
                raw |= quint64(quint8(data[i]) & 0x7F) << shift;
                shift += 7;
                if (!(quint8(data[i]) & 0x80))
                    break;
            }
            length = std::min<qsizetype>(i + 1, data.size());
            value.number = qint64(raw);
            if (base == QLatin1String("zigzag")) // Avro, protobuf sint: 0, -1, 1, -2 ...
                value.number = qint64(raw >> 1) ^ -qint64(raw & 1);
            else if (base == QLatin1String("sleb128") && shift < 64 && i < data.size() && (quint8(data[i]) & 0x40))
                value.number = qint64(raw | (~quint64(0) << shift));
            shown = shownNumber(raw, value.number, show, QString::number(value.number));
            type = base == QLatin1String("uleb128") ? QStringLiteral("ULEB128") : base == QLatin1String("zigzag") ? QStringLiteral("ZigZag varint") : QStringLiteral("SLEB128");
            value.meaning = enumMeaning(o.value(QLatin1String("enum")).toObject(), value.number, nullptr);
            if (!value.meaning.isEmpty())
                shown += QStringLiteral(" = ") + value.meaning;
        } else if (base == QLatin1String("vint") || base == QLatin1String("ebmlid")) {
            // EBML (Matroska): the leading zero bits tell the length; a size drops the marker bit,
            // an id keeps it.
            const quint8 first = quint8(b.number(pos, 1, true));
            int bytes = 1;
            while (bytes <= 8 && !(first & (0x80 >> (bytes - 1))))
                ++bytes;
            if (bytes > 8)
                bytes = 1;
            const quint64 raw = b.number(pos, bytes, true);
            const bool id = base == QLatin1String("ebmlid");
            quint64 number = id ? raw : raw & ~(quint64(0x80 >> (bytes - 1)) << (8 * (bytes - 1)));
            const bool unknown = !id && number == (quint64(1) << (7 * bytes)) - 1; // all ones: unknown size
            length = bytes;
            value.number = unknown ? -1 : qint64(number);
            shown = unknown ? QStringLiteral("unknown") : id ? QStringLiteral("0x") + QString::number(raw, 16).toUpper() : QString::number(number);
            value.meaning = enumMeaning(o.value(QLatin1String("enum")).toObject(), value.number, nullptr);
            if (!value.meaning.isEmpty())
                shown += QStringLiteral(" = ") + value.meaning;
            type = id ? QStringLiteral("EBML ID") : QStringLiteral("EBML size");
        } else if (base == QLatin1String("asn1len")) {
            // DER: one byte below 0x80, or 0x8N and N bytes.
            const quint8 first = quint8(b.number(pos, 1, true));
            if (first < 0x80) {
                length = 1;
                value.number = first;
            } else {
                const int n = std::min(first & 0x7F, 8);
                length = 1 + n;
                value.number = n == 0 ? -1 : qint64(b.number(pos + 1, n, true)); // 0x80: indefinite
            }
            shown = value.number < 0 ? QStringLiteral("indefinite") : QString::number(value.number);
            type = QStringLiteral("ASN.1 length");
        } else if (base == QLatin1String("pstring") || base == QLatin1String("pstring16") || base == QLatin1String("lstring32")) {
            // A length (1, 2 or 4 bytes) and that many bytes of text.
            const int prefix = base == QLatin1String("pstring") ? 1 : base == QLatin1String("pstring16") ? 2 : 4;
            const qint64 count = qint64(b.number(pos, prefix, big));
            length = prefix + std::min(count, limit - pos - prefix);
            value.text = QString::fromUtf8(b.bytes(pos + prefix, std::min<qint64>(count, 65536)));
            while (value.text.endsWith(QChar(0)))
                value.text.chop(1);
            value.isText = true;
            shown = value.text;
            type = QStringLiteral("Text (length %1)").arg(count);
        } else if (base == QLatin1String("ufstring")) {
            // Unreal Engine FString: Int32 count including the NUL; negative: that many UTF-16 units.
            // The NUL decides when the count does not end on one (broken or unusual saves), so
            // reading stays in step.
            const qint64 count = qint64(qint32(b.number(pos, 4, false)));
            const bool wide = count < 0;
            const int unit = wide ? 2 : 1;
            qint64 bytes = wide ? -count * 2 : count;
            type = QStringLiteral("FString");
            if (count != 0) {
                // A real FString has exactly one NUL, at its end: the first NUL must be there.
                const QByteArray scan = b.bytes(pos + 4, std::min<qint64>(limit - pos - 4, 65536));
                qsizetype nul = -1;
                for (qsizetype k = 0; k + unit - 1 < scan.size(); k += unit) {
                    if (scan[k] == 0 && (unit == 1 || scan[k + 1] == 0)) {
                        nul = k;
                        break;
                    }
                }
                if (nul >= 0 && nul + unit != bytes) {
                    bytes = nul + unit;
                    type = QStringLiteral("FString (length %1 does not end on its NUL; read up to the NUL)").arg(count);
                }
            }
            length = 4 + std::min(bytes, limit - pos - 4);
            const QByteArray data = b.bytes(pos + 4, std::min<qint64>(bytes, 65536));
            value.text = wide ? utf16(data, false) : QString::fromUtf8(data.left(data.indexOf('\0') >= 0 ? data.indexOf('\0') : data.size()));
            value.isText = true;
            shown = value.text;
        } else if (base == QLatin1String("cstring") || base == QLatin1String("cstring16")) {
            const bool wide = base == QLatin1String("cstring16");
            const QByteArray text = b.bytes(pos, std::min<qint64>(limit - pos, 65536));
            qsizetype nul = -1;
            for (qsizetype i = 0; i + (wide ? 1 : 0) < text.size(); i += wide ? 2 : 1) {
                if (text[i] == 0 && (!wide || text[i + 1] == 0)) {
                    nul = i;
                    break;
                }
            }
            length = nul >= 0 ? nul + (wide ? 2 : 1) : text.size();
            value.text = wide ? utf16(text.left(nul >= 0 ? nul : text.size()), big) : QString::fromLatin1(text.left(nul >= 0 ? nul : text.size()));
            value.isText = true;
            shown = value.text;
            type = wide ? QStringLiteral("UTF-16 (NUL-terminated)") : QStringLiteral("ASCII (NUL-terminated)");
        } else if (base == QLatin1String("guid")) {
            const QByteArray data = b.bytes(pos, 16);
            if (data.size() < 16)
                return;
            length = 16;
            // The first three groups are little endian (Microsoft).
            const QByteArray hex = data.toHex().toUpper();
            const auto swap = [&](int from, int count) {
                QByteArray part;
                for (int k = count - 1; k >= 0; --k)
                    part += hex.mid((from + k) * 2, 2);
                return QString::fromLatin1(part);
            };
            shown = big ? QStringLiteral("%1-%2-%3-%4-%5").arg(QString::fromLatin1(hex.mid(0, 8)), QString::fromLatin1(hex.mid(8, 4)),
                                                                QString::fromLatin1(hex.mid(12, 4)), QString::fromLatin1(hex.mid(16, 4)),
                                                                QString::fromLatin1(hex.mid(20, 12)))
                        : QStringLiteral("%1-%2-%3-%4-%5").arg(swap(0, 4), swap(4, 2), swap(6, 2), QString::fromLatin1(hex.mid(16, 4)),
                                                                QString::fromLatin1(hex.mid(20, 12)));
            value.text = shown;
            value.isText = true;
            type = QStringLiteral("GUID");
        } else {
            const std::optional<qint64> count = eval(match.count.isEmpty() ? QJsonValue(1) : QJsonValue(match.count), pos, limit);
            if (!count || *count <= 0)
                return;
            length = base == QLatin1String("utf16") ? *count * 2 : *count;
            const QByteArray data = b.bytes(pos, std::min(length, limit - pos));
            if (base == QLatin1String("char") || base == QLatin1String("utf8") || base == QLatin1String("octal")) {
                QByteArray text = data;
                while (text.endsWith('\0'))
                    text.chop(1);
                value.text = base == QLatin1String("utf8") ? QString::fromUtf8(text) : QString::fromLatin1(text);
                value.isText = true;
                if (base == QLatin1String("octal")) { // TAR sizes: "0000644 \0"
                    bool ok = false;
                    value.number = value.text.trimmed().toLongLong(&ok, 8);
                    value.isText = false;
                    shown = ok ? QString::number(value.number) + QStringLiteral(" (\"") + value.text.trimmed() + QStringLiteral("\")") : textOf(text);
                    type = QStringLiteral("Octal text[%1]").arg(*count);
                } else {
                    value.meaning = enumMeaning(o.value(QLatin1String("enum")).toObject(), 0, &value.text);
                    shown = value.meaning.isEmpty() ? value.text : value.text + QStringLiteral(" = ") + value.meaning;
                    type = base == QLatin1String("utf8") ? QStringLiteral("UTF-8[%1]").arg(*count) : QStringLiteral("ASCII[%1]").arg(*count);
                }
            } else if (base == QLatin1String("utf16")) {
                value.text = utf16(data, big);
                value.isText = true;
                shown = value.text;
                type = QStringLiteral("UTF-16[%1]").arg(*count);
            } else {
                shown = QString::fromLatin1(data.left(16).toHex(' ').toUpper()) + (length > 16 ? QStringLiteral(" …") : QString());
                type = QStringLiteral("Bytes[%1]").arg(*count);
                if (show == QLatin1String("ipv4") && data.size() == 4) {
                    shown = QStringLiteral("%1.%2.%3.%4").arg(quint8(data[0])).arg(quint8(data[1])).arg(quint8(data[2])).arg(quint8(data[3]));
                } else if (show == QLatin1String("ipv6") && data.size() == 16) {
                    QStringList groups;
                    for (int k = 0; k < 16; k += 2)
                        groups << QString::number((quint8(data[k]) << 8) | quint8(data[k + 1]), 16);
                    shown = groups.join(QLatin1Char(':'));
                } else if (show == QLatin1String("ether") && data.size() == 6) {
                    shown = QString::fromLatin1(data.toHex(':'));
                } else if (show == QLatin1String("oid") && !data.isEmpty()) {
                    // ASN.1 object identifier: 40 * a + b, then base-128 numbers.
                    QStringList parts;
                    quint64 n = 0;
                    for (qsizetype k = 0; k < data.size(); ++k) {
                        n = (n << 7) | (quint8(data[k]) & 0x7F);
                        if (quint8(data[k]) & 0x80)
                            continue;
                        if (parts.isEmpty()) {
                            const quint64 first = std::min<quint64>(n / 40, 2);
                            parts << QString::number(first) << QString::number(n - first * 40);
                        } else {
                            parts << QString::number(n);
                        }
                        n = 0;
                    }
                    value.text = parts.join(QLatin1Char('.'));
                    value.isText = true;
                    value.meaning = enumMeaning(o.value(QLatin1String("enum")).toObject(), 0, &value.text);
                    shown = value.meaning.isEmpty() ? value.text : value.text + QStringLiteral(" = ") + value.meaning;
                    type = QStringLiteral("OID");
                }
            }
        }
        length = std::min(length, limit - pos);
        if (length <= 0)
            return;
        if (m_target && !hidden && pos == m_target->start && !m_target->found) {
            found(base, big, length);
            return;
        }
        if (!hidden)
            b.field(name, type, shown, pos, length, parent);
        remember(o.value(QLatin1String("id")).toString(name), value, parent);
        if (o.contains(QLatin1String("id")))
            remember(name, value, parent);
        pos += length;
    }

    // The text field to edit is reached: the size fields of the sections around it.
    void found(const QString &base, bool big, qint64 length)
    {
        m_target->found = true;
        m_target->base = base;
        m_target->big = big;
        m_target->length = length;
        m_halt = true;
        for (auto it = m_open.rbegin(); it != m_open.rend(); ++it) {
            if (!it->sized)
                continue; // it ends where its items end: it grows with them
            Value size = it->sizeField;
            if (it->sizeField.at < 0 && !it->sizeId.isEmpty())
                size = lookup(it->index, it->sizeId); // a size read inside the section itself
            if (size.at < 0 || size.width <= 0) {
                m_target->error = QStringLiteral("size");
                return;
            }
            m_target->sizes.push_back(size);
        }
    }

    // "{type} chunk" -> "IHDR chunk".
    // Whether every {id} of a name has a value (read in the section or before).
    bool allKnown(const QString &name, int section) const
    {
        static const QRegularExpression placeholder(QStringLiteral("\\{([A-Za-z_][A-Za-z0-9_.]*)\\}"));
        for (QRegularExpressionMatchIterator it = placeholder.globalMatch(name); it.hasNext();) {
            const QString id = it.next().captured(1);
            const auto local = m_local.constFind(section);
            if (!(local != m_local.cend() && local->contains(id)) && !m_ids.contains(id))
                return false;
        }
        return true;
    }

    QString substitute(QString name, int section) const
    {
        if (!name.contains(QLatin1Char('{')))
            return name;
        static const QRegularExpression placeholder(QStringLiteral("\\{([A-Za-z_][A-Za-z0-9_.]*)\\}"));
        QRegularExpressionMatch match;
        qsizetype from = 0;
        while ((match = placeholder.match(name, from)).hasMatch()) {
            const Value value = lookup(section, match.captured(1));
            // A code with its meaning: "ftyp (file type)"; a number only by its meaning.
            QString text = value.key().trimmed(); // fixed-size text fields are padded with spaces
            if (!value.meaning.isEmpty())
                text = !value.isText || text.isEmpty() || value.meaning == value.text || value.meaning.startsWith(text + QLatin1Char(' ')) ? value.meaning
                                                                             : QStringLiteral("%1 (%2)").arg(value.text, value.meaning);
            name.replace(match.capturedStart(), match.capturedLength(), text);
            from = match.capturedStart() + text.size();
        }
        return name;
    }

    // ---------------------------------------------------------------- expressions

    // An expression is compiled once into a small tree, then only evaluated (a description
    // evaluates the same expressions for every record of a file).
    struct Node
    {
        enum Kind : quint8 { Number, Id, Here, Rest, Size, End, Negate, Not, Complement, Binary, Ternary, Call };
        enum Op : quint8 { Mul, Div, Mod, Add, Sub, Shl, Shr, Lt, Gt, Le, Ge, Eq, Ne, BitAnd, BitXor, BitOr, And, Or };
        Kind kind = Number;
        Op op = Add;
        qint64 number = 0;
        QString name;     // an id or a function
        QByteArray bytes; // the pattern of find/findLast
        std::vector<Node> kids;
    };

    struct Compiler
    {
        const QString &text;
        qsizetype i = 0;
        bool ok = true;

        void skip()
        {
            while (i < text.size() && text.at(i).isSpace())
                ++i;
        }
        bool take(const char *op)
        {
            skip();
            const QLatin1String s(op);
            if (text.mid(i, s.size()) != s)
                return false;
            // "&" is not the start of "&&", "|" not of "||", "<" not of "<<" or "<=" ...
            const QChar next = i + s.size() < text.size() ? text.at(i + s.size()) : QChar();
            if (s.size() == 1 && (s == QLatin1String("&") || s == QLatin1String("|")) && next == s.at(0))
                return false;
            if (s.size() == 1 && (s == QLatin1String("<") || s == QLatin1String(">")) && (next == QLatin1Char('=') || next == s.at(0)))
                return false;
            if (s.size() == 1 && s == QLatin1String("!") && next == QLatin1Char('='))
                return false;
            i += s.size();
            return true;
        }
        static Node binary(Node::Op op, Node left, Node right)
        {
            Node n;
            n.kind = Node::Binary;
            n.op = op;
            n.kids.push_back(std::move(left));
            n.kids.push_back(std::move(right));
            return n;
        }
        // 'text' or x'hex': the bytes of a search.
        std::optional<QByteArray> bytesLiteral()
        {
            skip();
            bool hex = false;
            if (i + 1 < text.size() && (text.at(i) == QLatin1Char('x') || text.at(i) == QLatin1Char('X')) && text.at(i + 1) == QLatin1Char('\'')) {
                hex = true;
                ++i;
            }
            if (i >= text.size() || text.at(i) != QLatin1Char('\''))
                return std::nullopt;
            const qsizetype end = text.indexOf(QLatin1Char('\''), i + 1);
            if (end < 0)
                return std::nullopt;
            const QString inner = text.mid(i + 1, end - i - 1);
            i = end + 1;
            return hex ? QByteArray::fromHex(inner.toLatin1()) : inner.toLatin1();
        }
        Node atom()
        {
            skip();
            if (take("(")) {
                Node inner = conditional();
                if (!take(")"))
                    ok = false;
                return inner;
            }
            for (const auto &[sign, kind] : {std::pair{"-", Node::Negate}, std::pair{"~", Node::Complement}, std::pair{"!", Node::Not}}) {
                if (take(sign)) {
                    Node n;
                    n.kind = kind;
                    n.kids.push_back(atom());
                    return n;
                }
            }
            const qsizetype start = i;
            while (i < text.size() && (text.at(i).isLetterOrNumber() || text.at(i) == QLatin1Char('_') || text.at(i) == QLatin1Char('.')))
                ++i;
            const QString token = text.mid(start, i - start);
            Node n;
            if (token.isEmpty()) {
                ok = false;
                return n;
            }
            bool number = false;
            const qint64 literal = token.startsWith(QStringLiteral("0x"), Qt::CaseInsensitive) ? token.mid(2).toLongLong(&number, 16)
                                                                                               : token.toLongLong(&number);
            if (number) {
                n.number = literal;
                return n;
            }
            static const QStringList functions{QStringLiteral("peek"), QStringLiteral("peekle"), QStringLiteral("peekn"), QStringLiteral("sum"),
                                               QStringLiteral("num"), QStringLiteral("min"), QStringLiteral("max"), QStringLiteral("find"),
                                               QStringLiteral("findLast"), QStringLiteral("hexnum")};
            if (functions.contains(token)) {
                n.kind = Node::Call;
                n.name = token;
                if (!take("("))
                    return ok = false, n;
                if (token == QLatin1String("find") || token == QLatin1String("findLast")) {
                    const std::optional<QByteArray> pattern = bytesLiteral();
                    if (!pattern || pattern->isEmpty())
                        return ok = false, n;
                    n.bytes = *pattern;
                    while (take(","))
                        n.kids.push_back(conditional());
                } else if (!take(")")) {
                    do
                        n.kids.push_back(conditional());
                    while (take(","));
                    if (!take(")"))
                        ok = false;
                    return n;
                } else {
                    return n;
                }
                if (!take(")"))
                    ok = false;
                return n;
            }
            n.kind = token == QLatin1String("here") ? Node::Here : token == QLatin1String("rest") ? Node::Rest
                     : token == QLatin1String("size") ? Node::Size : token == QLatin1String("end") ? Node::End : Node::Id;
            n.name = token;
            return n;
        }
        Node term()
        {
            Node result = atom();
            for (;;) {
                if (take("*"))
                    result = binary(Node::Mul, std::move(result), atom());
                else if (take("/"))
                    result = binary(Node::Div, std::move(result), atom());
                else if (take("%"))
                    result = binary(Node::Mod, std::move(result), atom());
                else
                    return result;
            }
        }
        Node additive()
        {
            Node result = term();
            for (;;) {
                if (take("+"))
                    result = binary(Node::Add, std::move(result), term());
                else if (take("-"))
                    result = binary(Node::Sub, std::move(result), term());
                else
                    return result;
            }
        }
        Node shift()
        {
            Node result = additive();
            for (;;) {
                if (take("<<"))
                    result = binary(Node::Shl, std::move(result), additive());
                else if (take(">>"))
                    result = binary(Node::Shr, std::move(result), additive());
                else
                    return result;
            }
        }
        Node relational()
        {
            Node result = shift();
            for (;;) {
                if (take("<="))
                    result = binary(Node::Le, std::move(result), shift());
                else if (take(">="))
                    result = binary(Node::Ge, std::move(result), shift());
                else if (take("<"))
                    result = binary(Node::Lt, std::move(result), shift());
                else if (take(">"))
                    result = binary(Node::Gt, std::move(result), shift());
                else
                    return result;
            }
        }
        Node equality()
        {
            Node result = relational();
            for (;;) {
                if (take("=="))
                    result = binary(Node::Eq, std::move(result), relational());
                else if (take("!="))
                    result = binary(Node::Ne, std::move(result), relational());
                else
                    return result;
            }
        }
        // Like in C: & ^ | bind weaker than the comparisons, && and || weaker still.
        Node bitAnd()
        {
            Node result = equality();
            while (take("&"))
                result = binary(Node::BitAnd, std::move(result), equality());
            return result;
        }
        Node bitXor()
        {
            Node result = bitAnd();
            while (take("^"))
                result = binary(Node::BitXor, std::move(result), bitAnd());
            return result;
        }
        Node bitOr()
        {
            Node result = bitXor();
            while (take("|"))
                result = binary(Node::BitOr, std::move(result), bitXor());
            return result;
        }
        Node logicalAnd()
        {
            Node result = bitOr();
            while (take("&&"))
                result = binary(Node::And, std::move(result), bitOr());
            return result;
        }
        Node logicalOr()
        {
            Node result = logicalAnd();
            while (take("||"))
                result = binary(Node::Or, std::move(result), logicalAnd());
            return result;
        }
        Node conditional()
        {
            Node condition = logicalOr();
            if (!take("?"))
                return condition;
            Node n;
            n.kind = Node::Ternary;
            n.kids.push_back(std::move(condition));
            n.kids.push_back(conditional());
            if (!take(":"))
                ok = false;
            n.kids.push_back(conditional());
            return n;
        }
    };

    qint64 evaluate(const Node &n, qint64 here, qint64 limit, bool &ok) const
    {
        switch (n.kind) {
        case Node::Number: return n.number;
        case Node::Here: return here;
        case Node::Rest: return limit - here;
        case Node::Size: return b.size();
        case Node::End: return limit;
        case Node::Id: {
            const auto it = m_ids.constFind(n.name);
            if (it == m_ids.cend()) {
                ok = false;
                return 0;
            }
            return it->number;
        }
        // Numbers from the file: arithmetic wraps around like the machine's (in unsigned,
        // where C++ defines it) instead of overflowing.
        case Node::Negate: return qint64(0 - quint64(evaluate(n.kids[0], here, limit, ok)));
        case Node::Complement: return ~evaluate(n.kids[0], here, limit, ok);
        case Node::Not: return evaluate(n.kids[0], here, limit, ok) == 0;
        case Node::Ternary:
            return evaluate(n.kids[0], here, limit, ok) != 0 ? evaluate(n.kids[1], here, limit, ok) : evaluate(n.kids[2], here, limit, ok);
        case Node::Binary: {
            const qint64 l = evaluate(n.kids[0], here, limit, ok);
            if (n.op == Node::And && l == 0)
                return 0;
            if (n.op == Node::Or && l != 0)
                return 1;
            const qint64 r = evaluate(n.kids[1], here, limit, ok);
            switch (n.op) {
            case Node::Mul: return qint64(quint64(l) * quint64(r));
            case Node::Div: return r == 0 || (r == -1 && l == std::numeric_limits<qint64>::min()) ? 0 : l / r;
            case Node::Mod: return r == 0 || r == -1 ? 0 : l % r;
            case Node::Add: return qint64(quint64(l) + quint64(r));
            case Node::Sub: return qint64(quint64(l) - quint64(r));
            case Node::Shl: return qint64(quint64(l) << std::clamp<qint64>(r, 0, 62));
            case Node::Shr: return l >> std::clamp<qint64>(r, 0, 62);
            case Node::Lt: return l < r;
            case Node::Gt: return l > r;
            case Node::Le: return l <= r;
            case Node::Ge: return l >= r;
            case Node::Eq: return l == r;
            case Node::Ne: return l != r;
            case Node::BitAnd: return l & r;
            case Node::BitXor: return l ^ r;
            case Node::BitOr: return l | r;
            case Node::And: return r != 0;
            case Node::Or: return r != 0;
            }
            return 0;
        }
        case Node::Call: {
            std::vector<qint64> a;
            for (const Node &kid : n.kids)
                a.push_back(evaluate(kid, here, limit, ok));
            const QString &f = n.name;
            if (f == QLatin1String("find"))
                return find(n.bytes, a.empty() ? here : a[0], a.size() > 1 ? a[1] : b.size());
            if (f == QLatin1String("findLast"))
                return findLast(n.bytes, a.empty() ? b.size() : a[0]);
            if (f == QLatin1String("num") && a.size() == 1) { // the decimal number written there (PDF)
                const QByteArray digits = b.bytes(a[0], 20);
                qsizetype k = 0;
                while (k < digits.size() && (digits[k] == ' ' || digits[k] == '\r' || digits[k] == '\n'))
                    ++k;
                qint64 value = 0;
                bool any = false;
                for (; k < digits.size() && digits[k] >= '0' && digits[k] <= '9'; ++k, any = true) {
                    if (value > (std::numeric_limits<qint64>::max() - 9) / 10)
                        return -1; // more digits than any offset has
                    value = value * 10 + (digits[k] - '0');
                }
                return any ? value : -1;
            }
            if (a.size() != 2) {
                ok = false;
                return 0;
            }
            if (f == QLatin1String("min"))
                return std::min(a[0], a[1]);
            if (f == QLatin1String("max"))
                return std::max(a[0], a[1]);
            if (f == QLatin1String("hexnum")) { // a number written in n hex digits (cpio)
                const QByteArray digits = b.bytes(a[0], std::clamp<qint64>(a[1], 1, 16));
                bool fine = false;
                const qint64 value = digits.toLongLong(&fine, 16);
                return fine ? value : -1;
            }
            if (f == QLatin1String("sum")) { // the bytes added up (OGG lacing)
                const QByteArray data = b.bytes(a[0], std::clamp<qint64>(a[1], 0, 65536));
                qint64 total = 0;
                for (const char c : data)
                    total += quint8(c);
                return total;
            }
            // peek (big endian), peekle, peekn (the section's byte order): n bytes at an offset.
            const qint64 count = std::clamp<qint64>(a[1], 1, 8);
            if (a[0] < 0 || a[0] + count > b.size())
                return -1;
            const bool big = f == QLatin1String("peek") || (f == QLatin1String("peekn") && m_big);
            return qint64(b.number(a[0], int(count), big));
        }
        }
        return 0;
    }

    // Numbers, field ids, the words here, rest, size, end and the functions above. nullopt if
    // an id is not known (yet) or the expression is broken.
    std::optional<qint64> eval(const QJsonValue &value, qint64 here, qint64 limit) const
    {
        if (value.isDouble())
            return qint64(value.toDouble());
        if (!value.isString())
            return std::nullopt;
        const QString text = value.toString();
        auto it = m_compiled.constFind(text);
        if (it == m_compiled.cend()) {
            Compiler compiler{text};
            Node root = compiler.conditional();
            compiler.skip();
            it = m_compiled.insert(text, compiler.ok && compiler.i >= text.size() ? std::make_shared<const Node>(std::move(root)) : nullptr);
        }
        if (!*it)
            return std::nullopt;
        bool ok = true;
        const qint64 result = evaluate(**it, here, limit, ok);
        if (!ok)
            return std::nullopt;
        return result;
    }

    // Searches in pieces (at most 64 MB from `from`).
    qint64 find(const QByteArray &pattern, qint64 from, qint64 to) const
    {
        constexpr qint64 kChunk = 1 << 20;
        to = std::min({to, b.size(), from + (qint64(64) << 20)});
        for (qint64 at = std::max<qint64>(0, from); at < to; at += kChunk - pattern.size() + 1) {
            const QByteArray data = b.bytes(at, std::min(kChunk, to - at));
            const qsizetype hit = data.indexOf(pattern);
            if (hit >= 0)
                return at + hit;
            if (data.size() < kChunk)
                break;
        }
        return -1;
    }
    qint64 findLast(const QByteArray &pattern, qint64 before) const
    {
        constexpr qint64 kChunk = 1 << 20;
        before = std::min(before, b.size());
        const qint64 stop = std::max<qint64>(0, before - (qint64(64) << 20));
        for (qint64 end = before; end > stop;) {
            const qint64 start = std::max(stop, end - kChunk);
            const QByteArray data = b.bytes(start, end - start);
            const qsizetype hit = data.lastIndexOf(pattern);
            if (hit >= 0)
                return start + hit;
            if (start == stop)
                break;
            end = start + pattern.size() - 1;
        }
        return -1;
    }

    RegionBuilder &b;
    bool m_big;
    QJsonObject m_types;
    int m_depth = 0;
    qint64 m_steps = 0;
    qint64 m_skipSteps = 0;
    qint64 m_maxSteps;
    QHash<QString, Value> m_ids;
    QHash<int, BinaryCategory> m_categories; // of the sections made so far
    QHash<int, QString> m_renames;           // section -> its name from a "rename" item
    QHash<int, std::vector<std::pair<QString, QString>>> m_inspect; // section -> "inspect" rows (templates)
    QHash<int, QHash<QString, Value>> m_local; // the values read directly in a section (for its name)
    mutable QHash<QString, std::shared_ptr<const Node>> m_compiled; // expressions, compiled once
    struct ParsedType
    {
        bool valid = false;
        QString base;  // "u32", "ufstring", ...
        QString order; // "le", "be" or empty
        QString count; // the [n] expression, or empty
    };
    QHash<QString, ParsedType> m_typeCache;
    // The sections being read, outermost first: whether each has a size and the field it comes
    // from (TextTarget). Only kept while a target is looked for.
    struct Open
    {
        int index = -1;
        QString labelBy;    // the id that names it for the game's profile ("propertyName")
        QString sizeId;     // the id its size is taken from ("propertySize"), or empty
        bool sized = false; // its size is given ("size"/"end"), not where its items end
        Value sizeField;    // the field of sizeId when the size was computed
    };
    std::vector<Open> m_open;
    TextTarget *m_target = nullptr;
    LabelProbe *m_probe = nullptr;
    qint64 m_focus = -1; // the offset the walk is for (target or probe): opaque parts around it are read
    std::shared_ptr<const std::vector<FormatProfile>> m_profiles;
    const FormatProfile *m_profile = nullptr;
    bool m_profileDecided = false;

    // The game's profile: the first whose "match" values fit the ids read so far; undecided
    // while one of them has not been read yet.
    const FormatProfile *profile()
    {
        if (m_profileDecided || !m_profiles)
            return m_profile;
        bool waiting = false;
        for (const FormatProfile &candidate : *m_profiles) {
            bool known = true, fits = true;
            for (const auto &[id, pattern] : candidate.match) {
                const auto value = m_ids.constFind(id);
                if (value == m_ids.cend()) {
                    known = false;
                    break;
                }
                fits = fits && pattern.match(value->key()).hasMatch();
            }
            if (!known) {
                waiting = true;
            } else if (fits) {
                m_profile = &candidate;
                m_profileDecided = true;
                return m_profile;
            }
        }
        m_profileDecided = !waiting;
        return nullptr;
    }
    QString labelFor(const QString &path, const QString &key)
    {
        const FormatProfile *own = profile();
        if (!own)
            return {};
        const QString exact = own->labels.value(path);
        return exact.isEmpty() ? own->labels.value(key) : exact;
    }
    bool m_halt = false; // the target was found
    qint64 m_windowEnd = std::numeric_limits<qint64>::max();

    bool stopped() const { return m_halt || b.stop(); }

    void remember(const QString &id, const Value &value, int parent)
    {
        m_ids.insert(id, value);
        if (parent >= 0)
            m_local[parent].insert(id, value);
    }
    // A value as the section saw it: its own fields first (nested sections may have read
    // fields with the same ids since).
    Value lookup(int section, const QString &id) const
    {
        if (const auto it = m_local.constFind(section); it != m_local.cend())
            if (const auto v = it->constFind(id); v != it->cend())
                return *v;
        return m_ids.value(id);
    }
};

} // namespace

std::unique_ptr<DescribedFormat> DescribedFormat::fromJson(const QByteArray &json, QString *error)
{
    const auto fail = [&](const QString &message) -> std::unique_ptr<DescribedFormat> {
        if (error)
            *error = message;
        return nullptr;
    };
    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(json, &parseError);
    if (parseError.error != QJsonParseError::NoError)
        return fail(QStringLiteral("JSON error at %1: %2").arg(parseError.offset).arg(parseError.errorString()));
    const QJsonObject o = document.object();
    auto format = std::make_unique<DescribedFormat>();
    format->m_id = o.value(QLatin1String("id")).toString();
    format->m_name = o.value(QLatin1String("name")).toString(format->m_id);
    if (format->m_id.isEmpty())
        return fail(QStringLiteral("\"id\" is missing"));
    if (!o.value(QLatin1String("items")).isArray())
        return fail(QStringLiteral("\"items\" (the structure) is missing"));
    for (const QJsonValue &extension : o.value(QLatin1String("extensions")).toArray())
        format->m_extensions << extension.toString().toLower();
    for (const QJsonValue &entry : o.value(QLatin1String("magic")).toArray()) {
        // {"offset": 0, "hex": "..."}, or several alternatives ("anyOf"); "within": search the
        // first bytes from the offset on instead of one place; "text": ASCII instead of hex.
        const QJsonObject magic = entry.toObject();
        Magic m;
        m.offset = qint64(magic.value(QLatin1String("offset")).toInteger());
        m.within = qint64(magic.value(QLatin1String("within")).toInteger());
        QJsonArray alternatives = magic.value(QLatin1String("anyOf")).toArray();
        if (magic.contains(QLatin1String("hex")))
            alternatives.append(magic.value(QLatin1String("hex")));
        for (const QJsonValue &hex : std::as_const(alternatives)) {
            const QByteArray bytes = QByteArray::fromHex(hex.toString().remove(QLatin1Char(' ')).toLatin1());
            if (!bytes.isEmpty())
                m.alternatives.push_back(bytes);
        }
        if (magic.contains(QLatin1String("text")))
            m.alternatives.push_back(magic.value(QLatin1String("text")).toString().toLatin1());
        if (m.alternatives.empty())
            return fail(QStringLiteral("a \"magic\" entry has no \"hex\" bytes"));
        format->m_magic.push_back(m);
    }
    if (format->m_extensions.isEmpty() && format->m_magic.empty())
        return fail(QStringLiteral("give \"extensions\" or \"magic\", so files can be recognized"));
    format->m_bigEndian = o.value(QLatin1String("byteOrder")).toString() == QLatin1String("big");
    format->m_description = o;
    return format;
}

int DescribedFormat::detect(const QString &fileName, QByteArrayView head) const
{
    const bool extension = m_extensions.contains(QFileInfo(fileName).suffix().toLower());
    // Without magic bytes only a "when" condition can recognize a file by its content.
    if (m_magic.empty() && !m_description.contains(QLatin1String("when")))
        return extension ? 70 : 0;
    // Every entry must match (one of its alternatives). The content decides: a file with the
    // magic bytes is this format whatever its name (.dat, .sav ...).
    for (const Magic &magic : m_magic) {
        bool matched = false;
        for (const QByteArray &bytes : magic.alternatives) {
            if (magic.within > 0) {
                const qint64 from = std::min<qint64>(magic.offset, head.size());
                const qint64 to = std::min<qint64>(head.size(), magic.offset + magic.within + bytes.size());
                matched = to > from && head.sliced(from, to - from).indexOf(bytes) >= 0;
            } else {
                matched = magic.offset + bytes.size() <= head.size() && head.sliced(magic.offset, bytes.size()) == bytes;
            }
            if (matched)
                break;
        }
        if (!matched)
            return 0;
    }
    // "when": a condition on the first bytes (e.g. a Java class and a Mach-O fat binary both
    // start with CAFEBABE; the next number tells them apart).
    if (m_description.contains(QLatin1String("when"))) {
        const QByteArray bytes = head.toByteArray();
        const std::function<QByteArray(qint64, qint64)> read = [&bytes](qint64 offset, qint64 length) { return bytes.mid(offset, length); };
        const std::atomic_bool cancelled = false;
        RegionBuilder builder(bytes.size(), read, cancelled);
        Interpreter interpreter(builder, m_bigEndian, {});
        if (interpreter.condition(m_description.value(QLatin1String("when"))) == 0)
            return 0;
    }
    // A condition alone is weaker evidence than magic bytes.
    return extension ? 100 : m_magic.empty() ? 60 : 90; // below a matching extension (70)
}

BinaryStructure DescribedFormat::analyze(qint64 size, const std::function<QByteArray(qint64, qint64)> &read,
                                         const std::atomic_bool &cancelled) const
{
    return analyzeFrom(size, read, cancelled, 0).structure;
}

BinaryWindow DescribedFormat::analyzeFrom(qint64 size, const std::function<QByteArray(qint64, qint64)> &read,
                                          const std::atomic_bool &cancelled, qint64 from) const
{
    RegionBuilder builder(size, read, cancelled);
    builder.setFrom(from);
    Interpreter interpreter(builder, m_bigEndian, m_description.value(QLatin1String("types")).toObject());
    interpreter.setProfiles(m_profiles);
    qint64 pos = 0;
    interpreter.items(m_description.value(QLatin1String("items")).toArray(), pos, size, -1);
    if (pos < size && builder.full()) // the rest is not unknown, it was not looked at
        interpreter.notAnalyzed(pos, size, -1);
    else if (pos < size && m_description.contains(QLatin1String("trailing")) && builder.keeps(pos))
        builder.section(m_description.value(QLatin1String("trailing")).toString(), BinaryCategory::Other, pos, size);
    if (builder.from() > 0) // the parts before the window: only the sections around later ones are there
        builder.markerField(QStringLiteral("Not analyzed yet (before the analyzed part; analyzed when you go there)"), 0,
                            builder.from(), -1);
    BinaryWindow window;
    window.from = builder.from();
    window.to = std::min(size, interpreter.windowEnd());
    window.structure = builder.finish();
    // The description's byte order is the data inspector's default for the file.
    if (m_description.contains(QLatin1String("byteOrder")))
        window.structure.byteOrder = m_bigEndian ? BinaryStructure::ByteOrder::Big : BinaryStructure::ByteOrder::Little;
    return window;
}

std::optional<FormatProfile> DescribedFormat::profileFromJson(const QByteArray &json, QString *error)
{
    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(json, &parseError);
    if (parseError.error != QJsonParseError::NoError) {
        *error = QStringLiteral("JSON error at %1: %2").arg(parseError.offset).arg(parseError.errorString());
        return std::nullopt;
    }
    if (!document.isObject()) {
        *error = QStringLiteral("a profile is a JSON object");
        return std::nullopt;
    }
    FormatProfile profile;
    profile.json = document.object();
    profile.name = profile.json.value(QLatin1String("name")).toString();
    const QJsonObject match = profile.json.value(QLatin1String("match")).toObject();
    for (auto it = match.begin(); it != match.end(); ++it) {
        const QRegularExpression pattern(QRegularExpression::wildcardToRegularExpression(it.value().toString(),
                                                                                        QRegularExpression::NonPathWildcardConversion),
                                         QRegularExpression::CaseInsensitiveOption);
        if (!pattern.isValid()) {
            *error = QStringLiteral("\"match\": \"%1\" is no valid pattern").arg(it.value().toString());
            return std::nullopt;
        }
        profile.match.emplace_back(it.key(), pattern);
    }
    const QJsonObject labels = profile.json.value(QLatin1String("labels")).toObject();
    for (auto it = labels.begin(); it != labels.end(); ++it)
        if (!it.value().toString().trimmed().isEmpty())
            profile.labels.insert(it.key(), it.value().toString().trimmed());
    for (auto it = profile.json.begin(); it != profile.json.end(); ++it)
        if (it.value().isObject() && it.key() != QLatin1String("match") && it.key() != QLatin1String("labels"))
            profile.tables.insert(it.key(), it.value());
    return profile;
}

void DescribedFormat::setProfiles(std::vector<FormatProfile> profiles)
{
    m_profiles = std::make_shared<const std::vector<FormatProfile>>(std::move(profiles));
}

QStringList DescribedFormat::profileIds() const
{
    QStringList ids;
    for (const QJsonValue &id : m_description.value(QLatin1String("profileMatch")).toArray())
        ids << id.toString();
    return ids;
}

std::optional<DescribedFormat::PartName> DescribedFormat::partNameAt(qint64 size, const std::function<QByteArray(qint64, qint64)> &read,
                                                                    const std::atomic_bool &cancelled, qint64 offset) const
{
    // Walk the file, keeping no parts, until the innermost labelBy section around the offset ends.
    RegionBuilder builder(size, read, cancelled);
    builder.setFrom(size);
    Interpreter interpreter(builder, m_bigEndian, m_description.value(QLatin1String("types")).toObject());
    interpreter.setProfiles(m_profiles);
    LabelProbe probe;
    probe.offset = offset;
    interpreter.setProbe(&probe);
    qint64 pos = 0;
    interpreter.items(m_description.value(QLatin1String("items")).toArray(), pos, size, -1);
    if (cancelled || !probe.found)
        return std::nullopt;
    PartName part;
    part.path = probe.path;
    part.key = probe.key;
    part.label = probe.label;
    part.profile = interpreter.chosenProfile();
    for (const QString &id : profileIds())
        if (const std::optional<Value> value = interpreter.idValue(id))
            part.ids.insert(id, value->key());
    return part;
}

void *DescribedFormat::extension(QByteArrayView name)
{
    if (name == QByteArrayView(kBinaryWindowsExtension))
        return static_cast<BinaryWindows *>(this);
    if (name == QByteArrayView(kBinaryTextEditingExtension))
        return static_cast<BinaryTextEditing *>(this);
    return nullptr;
}

bool DescribedFormat::canEditText(const QString &fieldType) const
{
    return fieldType.startsWith(QLatin1String("FString")) || fieldType == QLatin1String("ASCII (NUL-terminated)")
           || fieldType == QLatin1String("UTF-16 (NUL-terminated)") || fieldType.startsWith(QLatin1String("Text (length "));
}

namespace {

void putNumber(QByteArray &bytes, quint64 value, int width, bool big)
{
    for (int i = 0; i < width; ++i) {
        const int shift = 8 * (big ? width - 1 - i : i);
        bytes.append(char((value >> shift) & 0xFF));
    }
}

void putUtf16(QByteArray &bytes, const QString &text, bool big)
{
    for (const QChar c : text)
        putNumber(bytes, c.unicode(), 2, big);
}

// The bytes of a text field of `base` type holding `text`; nullopt with `error` if it cannot.
std::optional<QByteArray> encodedText(const QString &base, bool big, const QString &text, QString *error)
{
    QByteArray bytes;
    if (text.contains(QChar(0))) {
        *error = QCoreApplication::translate("wplus::binary::BinaryFormatsPlugin", "The text must not contain NUL characters.");
        return std::nullopt;
    }
    if (base == QLatin1String("ufstring")) {
        // Unreal Engine: ASCII as one byte per character, anything else as UTF-16 with a
        // negative count; the count includes the NUL; an empty string is a count of 0.
        if (text.isEmpty()) {
            putNumber(bytes, 0, 4, false);
            return bytes;
        }
        bool ascii = true;
        for (const QChar c : text)
            ascii = ascii && c.unicode() < 0x80;
        if (ascii) {
            putNumber(bytes, quint32(qint32(text.size() + 1)), 4, false);
            bytes += text.toLatin1();
            bytes.append('\0');
        } else {
            putNumber(bytes, quint32(-qint32(text.size() + 1)), 4, false);
            putUtf16(bytes, text, false);
            bytes.append(2, '\0');
        }
        return bytes;
    }
    if (base == QLatin1String("cstring")) {
        for (const QChar c : text) {
            if (c.unicode() > 0xFF) {
                *error = QCoreApplication::translate("wplus::binary::BinaryFormatsPlugin", "The field holds single-byte text: \"%1\" cannot be written in it.").arg(c);
                return std::nullopt;
            }
        }
        bytes = text.toLatin1();
        bytes.append('\0');
        return bytes;
    }
    if (base == QLatin1String("cstring16")) {
        putUtf16(bytes, text, big);
        bytes.append(2, '\0');
        return bytes;
    }
    const int prefix = base == QLatin1String("pstring") ? 1 : base == QLatin1String("pstring16") ? 2 : base == QLatin1String("lstring32") ? 4 : 0;
    if (prefix > 0) {
        const QByteArray utf8 = text.toUtf8();
        if (prefix < 4 && utf8.size() >= (qsizetype(1) << (8 * prefix))) {
            *error = QCoreApplication::translate("wplus::binary::BinaryFormatsPlugin", "The text is too long for this field (at most %1 bytes).").arg((1 << (8 * prefix)) - 1);
            return std::nullopt;
        }
        putNumber(bytes, quint64(utf8.size()), prefix, big);
        return bytes + utf8;
    }
    *error = QCoreApplication::translate("wplus::binary::BinaryFormatsPlugin", "This field's text cannot be edited.");
    return std::nullopt;
}

} // namespace

bool DescribedFormat::textChanges(qint64 size, const std::function<QByteArray(qint64, qint64)> &read,
                                  const std::atomic_bool &cancelled, qint64 fieldStart, qint64 fieldEnd, const QString &text,
                                  std::vector<BinaryChange> *changes, QString *error) const
{
    QString problem;
    const auto fail = [&](const QString &message) {
        if (error)
            *error = message;
        return false;
    };
    // Walk the file up to the field, keeping no parts, to learn its type and the sizes around it.
    RegionBuilder builder(size, read, cancelled);
    builder.setFrom(size);
    Interpreter interpreter(builder, m_bigEndian, m_description.value(QLatin1String("types")).toObject());
    interpreter.setProfiles(m_profiles); // a game's own structures change what is read
    TextTarget target;
    target.start = fieldStart;
    interpreter.setTarget(&target);
    qint64 pos = 0;
    interpreter.items(m_description.value(QLatin1String("items")).toArray(), pos, size, -1);
    if (cancelled)
        return fail({});
    if (!target.found || target.length != fieldEnd - fieldStart)
        return fail(QCoreApplication::translate("wplus::binary::BinaryFormatsPlugin", "The field was not found where it was; the file has changed."));
    if (!target.error.isEmpty())
        return fail(QCoreApplication::translate("wplus::binary::BinaryFormatsPlugin", "A part around the field has a size that cannot be adjusted, so its text cannot get another length."));
    const std::optional<QByteArray> bytes = encodedText(target.base, target.big, text, &problem);
    if (!bytes)
        return fail(problem);
    const qint64 delta = bytes->size() - target.length;
    std::vector<BinaryChange> result{{fieldStart, fieldEnd, *bytes}};
    QSet<qint64> done;
    for (const Value &sizeField : target.sizes) {
        if (delta == 0)
            break;
        if (done.contains(sizeField.at))
            continue; // two sections measured by one field
        done.insert(sizeField.at);
        const qint64 value = sizeField.number + delta;
        const int bits = 8 * sizeField.width;
        const bool fits = sizeField.isSigned ? (bits >= 64 || (value >= -(qint64(1) << (bits - 1)) && value < (qint64(1) << (bits - 1))))
                                             : (value >= 0 && (bits >= 64 || value < (qint64(1) << bits)));
        if (!fits || value < 0)
            return fail(QCoreApplication::translate("wplus::binary::BinaryFormatsPlugin", "A size around the field would not fit into its field."));
        QByteArray number;
        putNumber(number, quint64(value), sizeField.width, sizeField.big);
        result.push_back({sizeField.at, sizeField.at + sizeField.width, number});
    }
    std::sort(result.begin(), result.end(), [](const BinaryChange &a, const BinaryChange &b) { return a.start > b.start; });
    *changes = std::move(result);
    return true;
}

} // namespace wplus::binary

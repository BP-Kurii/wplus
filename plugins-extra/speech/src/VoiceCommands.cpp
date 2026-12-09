#include "VoiceCommands.h"

#include "Dictation.h"

#include <QRegularExpression>

#include <algorithm>

namespace speech {

namespace {

constexpr auto kOptions = QRegularExpression::CaseInsensitiveOption | QRegularExpression::UseUnicodePropertiesOption;

// The utterance without the punctuation Whisper puts around it.
QString clean(QString text)
{
    text = text.trimmed();
    static const QString edge = QStringLiteral(".!?,;:");
    while (!text.isEmpty() && edge.contains(text.back()))
        text.chop(1);
    return text.trimmed();
}

// A spoken text value without quotes and punctuation around it ("„Error“." -> "Error").
QString unquote(QString text)
{
    static const QString marks = QStringLiteral("\"'„“”‚‘’«».,;:!?");
    text = text.trimmed();
    while (!text.isEmpty() && marks.contains(text.front()))
        text.remove(0, 1);
    while (!text.isEmpty() && marks.contains(text.back()))
        text.chop(1);
    return text.trimmed();
}

bool isOneOf(const QString &plain, std::initializer_list<const char *> phrases)
{
    for (const char *phrase : phrases)
        if (plain == QString::fromUtf8(phrase))
            return true;
    return false;
}

// "2", "zwei", "zweite", "second" -> 2; 0 when it is none of them.
int number(const QString &word)
{
    const QString w = word.toLower();
    static const QList<QStringList> words{
        {QStringLiteral("1"), QStringLiteral("eins"), QStringLiteral("erste"), QStringLiteral("ersten"), QStringLiteral("one"), QStringLiteral("first")},
        {QStringLiteral("2"), QStringLiteral("zwei"), QStringLiteral("zweite"), QStringLiteral("zweiten"), QStringLiteral("two"), QStringLiteral("second")},
        {QStringLiteral("3"), QStringLiteral("drei"), QStringLiteral("dritte"), QStringLiteral("dritten"), QStringLiteral("three"), QStringLiteral("third")},
        {QStringLiteral("4"), QStringLiteral("vier"), QStringLiteral("vierte"), QStringLiteral("vierten"), QStringLiteral("four"), QStringLiteral("fourth")},
        {QStringLiteral("5"), QString::fromUtf8("fünf"), QString::fromUtf8("fünfte"), QString::fromUtf8("fünften"), QStringLiteral("five"), QStringLiteral("fifth")},
        {QStringLiteral("6"), QStringLiteral("sechs"), QStringLiteral("sechste"), QStringLiteral("sechsten"), QStringLiteral("six"), QStringLiteral("sixth")},
    };
    for (int i = 0; i < words.size(); ++i)
        if (words[i].contains(w))
            return i + 1;
    return 0;
}

int distance(const QString &a, const QString &b)
{
    std::vector<int> row(size_t(b.size()) + 1);
    for (size_t j = 0; j < row.size(); ++j)
        row[j] = int(j);
    for (qsizetype i = 1; i <= a.size(); ++i) {
        int diagonal = row[0];
        row[0] = int(i);
        for (qsizetype j = 1; j <= b.size(); ++j) {
            const int up = row[size_t(j)];
            row[size_t(j)] = std::min({up + 1, row[size_t(j) - 1] + 1, diagonal + (a[i - 1] == b[j - 1] ? 0 : 1)});
            diagonal = up;
        }
    }
    return row.back();
}

double similarity(const QString &a, const QString &b)
{
    const qsizetype longest = std::max(a.size(), b.size());
    return longest == 0 ? 1.0 : 1.0 - double(distance(a, b)) / double(longest);
}

// The words of a spoken phrase that belong to the grammar.
const QString kVerb = QString::fromUtf8(
    "(?:(?:bitte|please)\\s+)?(?:füg(?:e|en)?|fühge|setz(?:e|en)?|schreib(?:e|en)?|erstell(?:e|en)?|mach(?:e|en)?|leg(?:e|en)?|"
    "add|insert|write|create|make|put)");
const QString kArticle = QStringLiteral("(?:die|eine|einen|ein|den|der|das|a|an|the)");
const QString kTail = QStringLiteral("(?:\\s+(?:hinzu|ein|an|dazu|here|hier))?");

VoiceCommand findOrCount(const QString &text)
{
    VoiceCommand command;
    static const QRegularExpression find(QString::fromUtf8(
        "^(?:(?:bitte|please)\\s+)?(?:such(?:e|en)?|find(?:e|en)?|search(?:\\s+for)?|look\\s+for|markier(?:e|en)?|select)\\s+(?:(?:nach|for)\\s+)?"
        "(?:(?:dem|den|das|der|the)\\s+)?(?:(wort|begriff|text|word|term|text)\\s+)?(.+)$"), kOptions);
    static const QRegularExpression count(QString::fromUtf8(
        "^(?:(?:bitte|please)\\s+)?(?:zähl(?:e|en)?|count)\\s+(?:(?:das|dem|die|den|der|the)\\s+)?"
        "(?:(wort|begriff|text|word|term|vorkommen\\s+von|occurrences\\s+of)\\s+)?(.+?)"
        "(?:\\s+(?:im\\s+dokument|in\\s+the\\s+document))?$"), kOptions);
    static const QRegularExpression howOften(QString::fromUtf8(
        "^(?:wie\\s+oft\\s+(?:kommt|steht|gibt\\s+es)|how\\s+(?:often|many\\s+times)\\s+(?:does|is))\\s+"
        "(?:(?:das|der|die|the)\\s+)?(?:(wort|begriff|text|word|term)\\s+)?(.+?)"
        "(?:\\s+(?:vor|drin|im\\s+dokument\\s+vor|appear|occur|there|in\\s+the\\s+document))*$"), kOptions);
    QRegularExpressionMatch match = find.match(text);
    if (match.hasMatch()) {
        command.kind = VoiceCommand::Kind::Find;
    } else if ((match = count.match(text)).hasMatch() || (match = howOften.match(text)).hasMatch()) {
        command.kind = VoiceCommand::Kind::Count;
    } else {
        return command;
    }
    const QString word = match.captured(1).toLower();
    command.wholeWord = word == QLatin1String("wort") || word == QLatin1String("word");
    command.text = unquote(match.captured(2));
    if (command.text.isEmpty())
        command.kind = VoiceCommand::Kind::None;
    return command;
}

VoiceCommand heading(const QString &text)
{
    VoiceCommand command;
    static const QRegularExpression pattern(
        QString::fromUtf8("^(?:%1\\s+)?(?:%2\\s+)?(?:neue\\s+|new\\s+)?"
                          "(?:(erste|ersten|zweite|zweiten|dritte|dritten|vierte|vierten|fünfte|fünften|sechste|sechsten|"
                          "first|second|third|fourth|fifth|sixth)\\s+)?(?:überschrift|headline|heading)"
                          "(?:\\s+(?:der\\s+)?(?:ebene|stufe|level)\\s+(\\w+)|\\s+(\\d))?[\\s:,]+(.+?)%3$")
            .arg(kVerb, kArticle, kTail),
        kOptions);
    const QRegularExpressionMatch match = pattern.match(text);
    if (!match.hasMatch())
        return command;
    int level = 1;
    for (int group : {2, 3, 1}) {
        if (!match.captured(group).isEmpty()) {
            level = number(match.captured(group));
            if (level == 0)
                return command; // "Überschrift Ebene Blau": no level
            break;
        }
    }
    command.kind = VoiceCommand::Kind::Heading;
    command.level = level;
    command.text = unquote(match.captured(4));
    if (command.text.isEmpty())
        command.kind = VoiceCommand::Kind::None;
    return command;
}

VoiceCommand property(const QString &text)
{
    VoiceCommand command;
    static const QRegularExpression pattern(
        QStringLiteral("^(?:%1\\s+)?(?:%2\\s+)?(?:neuen?\\s+|neue\\s+|new\\s+)?(?:property|eigenschaft|propertie)\\s+"
                       "(?:(?:namens|named|called|mit\\s+dem\\s+namen)\\s+)?(.+?)"
                       "(?:\\s+(?:vom\\s+typ|des\\s+typs|mit\\s+(?:dem\\s+)?typ|als|of\\s+type|with\\s+type|as)\\s+(\\S+))?"
                       "(?:\\s+((?:mit|with|nur|only|ohne|without)\\s+.+?))?%3$")
            .arg(kVerb, kArticle, kTail),
        kOptions);
    const QRegularExpressionMatch match = pattern.match(text);
    if (!match.hasMatch())
        return command;
    command.kind = VoiceCommand::Kind::Property;
    command.text = unquote(match.captured(1));
    command.type = unquote(match.captured(2));
    const QString accessors = match.captured(3).toLower();
    if (!accessors.isEmpty()) {
        const bool without = accessors.startsWith(QLatin1String("ohne")) || accessors.startsWith(QLatin1String("without"));
        const bool getter = accessors.contains(QLatin1String("getter")) || accessors.contains(QLatin1String("get"));
        const bool setter = accessors.contains(QLatin1String("setter")) || accessors.contains(QLatin1String("set"));
        if (without) {
            command.getter = !getter || setter; // "ohne Setter": getter only
            command.setter = !setter;
        } else if (getter || setter) {
            command.getter = getter;
            command.setter = setter;
        }
    }
    if (command.text.isEmpty())
        command.kind = VoiceCommand::Kind::None;
    return command;
}

// Without the words around a command: "Auswahl kopieren", "Kopiere die Auswahl", "Bitte
// speichern", "Dokument schließen" (a close word then finds "Kopieren" for "kopiere").
QString withoutFillers(const QString &name)
{
    static const QStringList fillers{
        QStringLiteral("auswahl"), QStringLiteral("markierung"), QStringLiteral("markierten"), QStringLiteral("text"),
        QStringLiteral("den"), QStringLiteral("die"), QStringLiteral("das"), QStringLiteral("bitte"), QStringLiteral("mal"),
        QStringLiteral("jetzt"), QStringLiteral("dokument"), QStringLiteral("datei"), QStringLiteral("the"),
        QStringLiteral("selection"), QStringLiteral("selected"), QStringLiteral("please"), QStringLiteral("now"),
        QStringLiteral("document"), QStringLiteral("file")};
    QStringList kept;
    for (const QString &word : name.split(QLatin1Char(' ')))
        if (!fillers.contains(word))
            kept << word;
    return kept.join(QLatin1Char(' '));
}

// The last part of a menu path ("Codierung › UTF-8" -> "UTF-8") and the parts before it.
QStringList pathParts(const QString &path)
{
    static const QRegularExpression separator(QStringLiteral("\\s*(?:\u203A|>)\\s*"));
    return path.split(separator, Qt::SkipEmptyParts);
}

// The best of `names` for `wanted`: exactly (also without spaces), else a clear winner of the
// close ones; -1 when none.
int bestName(const QString &wanted, const std::vector<QStringList> &names)
{
    const QString compact = QString(wanted).remove(QLatin1Char(' '));
    std::vector<int> exact;
    for (size_t i = 0; i < names.size(); ++i)
        for (const QString &name : names[i])
            if (QString(name).remove(QLatin1Char(' ')) == compact) {
                exact.push_back(int(i));
                break;
            }
    if (exact.size() == 1)
        return exact.front();
    if (exact.size() > 1 || compact.size() < 3)
        return -1;
    int best = -1;
    double bestScore = 0.0;
    double second = 0.0;
    for (size_t i = 0; i < names.size(); ++i) {
        double score = 0.0;
        for (const QString &name : names[i])
            score = std::max(score, similarity(QString(name).remove(QLatin1Char(' ')), compact));
        if (score > bestScore) {
            second = bestScore;
            bestScore = score;
            best = int(i);
        } else if (score > second) {
            second = score;
        }
    }
    return bestScore >= 0.8 && bestScore - second >= 0.05 ? best : -1;
}

} // namespace

QString VoiceCommands::withoutPoliteness(const QString &spoken)
{
    static const QRegularExpression asking(
        QString::fromUtf8("^(?:kannst|könntest|würdest|kann|könnte|würde|können|könnten|würden|can|could|would|will)\\s+"
                          "(?:du|sie|ihr|man|you)\\s+"),
        kOptions);
    static const QStringList fillers{
        QStringLiteral("bitte"),   QString::fromUtf8("bitteschön"), QStringLiteral("endlich"),  QStringLiteral("mal"),
        QStringLiteral("doch"),    QStringLiteral("jetzt"),         QStringLiteral("nun"),      QStringLiteral("noch"),
        QStringLiteral("nochmal"), QStringLiteral("nochmals"),      QStringLiteral("einfach"),  QStringLiteral("eben"),
        QStringLiteral("schnell"), QStringLiteral("gleich"),        QStringLiteral("sofort"),   QStringLiteral("halt"),
        QStringLiteral("mir"),     QStringLiteral("danke"),         QStringLiteral("please"),   QStringLiteral("now"),
        QStringLiteral("just"),    QStringLiteral("kindly"),        QStringLiteral("quickly"),  QStringLiteral("thanks")};
    QString text = clean(spoken);
    text.remove(asking);
    QStringList kept;
    for (const QString &word : text.split(QLatin1Char(' '), Qt::SkipEmptyParts)) {
        QString bare = word.toLower();
        while (!bare.isEmpty() && QStringLiteral(",;:!?.").contains(bare.back()))
            bare.chop(1);
        if (!fillers.contains(bare))
            kept << word;
    }
    return clean(kept.join(QLatin1Char(' ')));
}

VoiceCommand VoiceCommands::textEdit(const QString &spoken)
{
    // Without "bitte", "endlich", ... first: "Schreibe bitte schönes fett" is not about
    // "bitte schönes". With them, if that leaves nothing: "Schreibe endlich fett".
    const QString polite = withoutPoliteness(spoken);
    if (polite != clean(spoken)) {
        if (VoiceCommand command = textEditAsSaid(polite); command.kind != VoiceCommand::Kind::None)
            return command;
    }
    return textEditAsSaid(spoken);
}

VoiceCommand VoiceCommands::textEditAsSaid(const QString &spoken)
{
    VoiceCommand command;
    const QString text = clean(spoken);
    // "Lösche den letzten Satz" (Whisper: "Lösch in den letzten Satz"), "Streiche den letzten Punkt".
    static const QRegularExpression remove(
        QString::fromUtf8("^(?:lösche|lösch|löschen|entferne|entfern|streiche|streich|delete|remove|erase)(?:\\s+(?:in|mir))?"
                          "\\s+(?:(?:den|das|die|the)\\s+)?(?:letzten?|letztes|vorigen?|last|previous)\\s+(\\S+)$"),
        kOptions);
    // "Letzten Satz löschen", "Den letzten Punkt streichen".
    static const QRegularExpression removeAfter(
        QString::fromUtf8("^(?:(?:den|das|die|the)\\s+)?(?:letzten?|letztes|letzte|vorigen?|last|previous)\\s+(\\S+)\\s+"
                          "(?:löschen|entfernen|streichen|weg|wegmachen|delete|remove|erase)$"),
        kOptions);
    QRegularExpressionMatch m = remove.match(text);
    if (!m.hasMatch())
        m = removeAfter.match(text);
    if (m.hasMatch()) {
        static const QHash<QString, TextUnit> units{
            {QStringLiteral("satz"), TextUnit::Sentence},       {QStringLiteral("sentence"), TextUnit::Sentence},
            {QStringLiteral("wort"), TextUnit::Word},           {QStringLiteral("word"), TextUnit::Word},
            {QStringLiteral("zeile"), TextUnit::Line},          {QStringLiteral("line"), TextUnit::Line},
            {QStringLiteral("absatz"), TextUnit::Paragraph},    {QStringLiteral("paragraph"), TextUnit::Paragraph},
            {QStringLiteral("punkt"), TextUnit::Point},         {QStringLiteral("point"), TextUnit::Point},
            {QStringLiteral("stichpunkt"), TextUnit::ListItem}, {QString::fromUtf8("aufzählungspunkt"), TextUnit::ListItem},
            {QStringLiteral("listenpunkt"), TextUnit::ListItem}, {QStringLiteral("eintrag"), TextUnit::ListItem},
            {QStringLiteral("item"), TextUnit::ListItem},       {QStringLiteral("bullet"), TextUnit::ListItem},
            {QStringLiteral("period"), TextUnit::Period},       {QStringLiteral("full stop"), TextUnit::Period},
        };
        const auto it = units.constFind(Dictation::simplified(m.captured(1)));
        if (it != units.constEnd()) {
            command.kind = VoiceCommand::Kind::DeleteLast;
            command.unit = int(*it);
        }
        return command;
    }
    // "Schreibe schönes kursiv", "Mache das Wort schönes fett", "Unterstreiche schönes",
    // "Streiche schönes durch", "Make nice bold", "Underline nice".
    static const QHash<QString, QString> styles{
        {QStringLiteral("fett"), QStringLiteral("bold")},          {QStringLiteral("dick"), QStringLiteral("bold")},
        {QStringLiteral("fettgedruckt"), QStringLiteral("bold")},  {QStringLiteral("bold"), QStringLiteral("bold")},
        {QStringLiteral("kursiv"), QStringLiteral("italic")},      {QStringLiteral("italic"), QStringLiteral("italic")},
        {QStringLiteral("schräg"), QStringLiteral("italic")},      {QStringLiteral("unterstrichen"), QStringLiteral("underline")},
        {QStringLiteral("underlined"), QStringLiteral("underline")}, {QStringLiteral("durchgestrichen"), QStringLiteral("strike")},
        {QStringLiteral("strikethrough"), QStringLiteral("strike")}};
    static const QRegularExpression write(
        QString::fromUtf8("^(?:schreibe|schreib|mache|mach|formatiere|setze|setz|make|format|write)\\s+(?:(?:das\\s+wort|the\\s+word)\\s+)?"
                          "(.+?)\\s+(?:in\\s+|als\\s+|as\\s+)?(fett|dick|fettgedruckt|kursiv|schräg|unterstrichen|durchgestrichen|"
                          "bold|italic|underlined|strikethrough)$"),
        kOptions);
    static const QRegularExpression writeAfter(
        QString::fromUtf8("^(?:(?:das\\s+wort|the\\s+word)\\s+)?(.+?)\\s+(?:in\\s+|als\\s+|as\\s+)?(fett|dick|fettgedruckt|kursiv|schräg|"
                          "unterstrichen|durchgestrichen)\\s+(?:machen|schreiben|formatieren|setzen|darstellen)$"),
        kOptions);
    static const QRegularExpression underlineAfter(
        QString::fromUtf8("^(?:(?:das\\s+wort|the\\s+word)\\s+)?(.+?)\\s+(unterstreichen|durchstreichen)$"), kOptions);
    static const QRegularExpression underline(
        QString::fromUtf8("^(?:unterstreiche|unterstreich|underline)\\s+(?:(?:das\\s+wort|the\\s+word)\\s+)?(.+)$"), kOptions);
    static const QRegularExpression strike(
        QString::fromUtf8("^(?:streiche|streich|strike)\\s+(?:(?:das\\s+wort|the\\s+word)\\s+)?(.+?)\\s+(?:durch|through|out)$"),
        kOptions);
    QString target;
    QString style;
    if (const QRegularExpressionMatch m = write.match(text); m.hasMatch()) {
        target = m.captured(1);
        style = styles.value(m.captured(2).toLower());
    } else if (const QRegularExpressionMatch m4 = writeAfter.match(text); m4.hasMatch()) {
        target = m4.captured(1);
        style = styles.value(m4.captured(2).toLower());
    } else if (const QRegularExpressionMatch m5 = underlineAfter.match(text); m5.hasMatch()) {
        target = m5.captured(1);
        style = m5.captured(2).toLower() == QLatin1String("unterstreichen") ? QStringLiteral("underline") : QStringLiteral("strike");
    } else if (const QRegularExpressionMatch m2 = underline.match(text); m2.hasMatch()) {
        target = m2.captured(1);
        style = QStringLiteral("underline");
    } else if (const QRegularExpressionMatch m3 = strike.match(text); m3.hasMatch()) {
        target = m3.captured(1);
        style = QStringLiteral("strike");
    }
    target = unquote(target);
    if (!target.isEmpty() && !style.isEmpty()) {
        command.kind = VoiceCommand::Kind::Emphasis;
        command.text = target;
        command.type = style;
    }
    return command;
}

QString VoiceCommands::spokenName(const QString &text)
{
    QString t = text.toLower();
    t.replace(QStringLiteral("++"), QStringLiteral(" plus plus "));
    t.replace(QLatin1Char('#'), QStringLiteral(" sharp "));
    // How Whisper writes what was said: "Zeh Scharp", "Bätsch", "Jason", "UTF acht".
    static const QHash<QString, QString> sounds{
        {QStringLiteral("zeh"), QStringLiteral("c")},          {QStringLiteral("ce"), QStringLiteral("c")},
        {QStringLiteral("cee"), QStringLiteral("c")},          {QStringLiteral("see"), QStringLiteral("c")},
        {QStringLiteral("cpp"), QStringLiteral("c plus plus")}, {QStringLiteral("scharp"), QStringLiteral("sharp")},
        {QStringLiteral("scharf"), QStringLiteral("sharp")},   {QStringLiteral("schaap"), QStringLiteral("sharp")},
        {QStringLiteral("schap"), QStringLiteral("sharp")},    {QStringLiteral("shap"), QStringLiteral("sharp")},
        {QStringLiteral("sharb"), QStringLiteral("sharp")},    {QStringLiteral("plas"), QStringLiteral("plus")},
        {QString::fromUtf8("bätsch"), QStringLiteral("batch")}, {QString::fromUtf8("bätch"), QStringLiteral("batch")},
        {QStringLiteral("betsch"), QStringLiteral("batch")},   {QStringLiteral("batsch"), QStringLiteral("batch")},
        {QStringLiteral("betch"), QStringLiteral("batch")},    {QStringLiteral("jason"), QStringLiteral("json")},
        {QStringLiteral("jayson"), QStringLiteral("json")},    {QStringLiteral("dschason"), QStringLiteral("json")},
        {QStringLiteral("dschejson"), QStringLiteral("json")}, {QStringLiteral("jaml"), QStringLiteral("yaml")},
        {QStringLiteral("jamel"), QStringLiteral("yaml")},     {QStringLiteral("acht"), QStringLiteral("8")},
        {QStringLiteral("eight"), QStringLiteral("8")},        {QStringLiteral("sechzehn"), QStringLiteral("16")},
        {QStringLiteral("sixteen"), QStringLiteral("16")},     {QString::fromUtf8("zweiunddreißig"), QStringLiteral("32")},
        {QStringLiteral("mit"), QString()},                    {QStringLiteral("with"), QString()},
        {QStringLiteral("ohne"), QString()},                   {QStringLiteral("without"), QString()},
    };
    QStringList out;
    for (const QString &word : Dictation::simplified(t).split(QLatin1Char(' '), Qt::SkipEmptyParts)) {
        const auto it = sounds.constFind(word);
        const QString w = it == sounds.constEnd() ? word : *it;
        if (!w.isEmpty())
            out << w;
    }
    return out.join(QLatin1Char(' '));
}

VoiceCommand VoiceCommands::setTo(const QString &spoken, const std::vector<MenuCommand> &menu)
{
    VoiceCommand result;
    const QString text = clean(spoken);
    static const QRegularExpression set(
        QString::fromUtf8("^(?:setze|setz|stelle|stell|ändere|änder|wechsle|wechsel|schalte|schalt|mache|mach|set|change|switch)"
                          "\\s+(?:(?:die|das|den|der|the)\\s+)?(.+?)\\s+(?:auf|zu|nach|in|to|into)\\s+(.+?)(?:\\s+um)?$"),
        kOptions);
    static const QRegularExpression convert(
        QString::fromUtf8("^(?:konvertiere|konvertier|wandle|wandel|convert)\\s+(?:(?:die|das|den|the)\\s+)?"
                          "(?:(?:datei|dokument|kodierung|codierung|file|document|encoding)\\s+)?(?:in|nach|zu|to|into)\\s+(.+?)(?:\\s+um)?$"),
        kOptions);
    // A misheard verb before a known group: "Letze Sprache auf Markdown".
    static const QRegularExpression anyVerb(
        QString::fromUtf8("^(?:\\S+\\s+)?(?:(?:die|das|den|der|the)\\s+)?(sprache|programmiersprache|kodierung|codierung|format|"
                       "dateityp|syntax|language|encoding)\\s+(?:auf|zu|nach|in|to|into)\\s+(.+?)"
                       "(?:\\s+(?:um|setzen|stellen|umstellen|ändern|wechseln|umschalten))?$"),
        kOptions);
    // "Sprache C++", "Kodierung UTF-8".
    static const QRegularExpression named(
        QStringLiteral("^(sprache|programmiersprache|kodierung|codierung|language|encoding)\\s+(.+)$"), kOptions);
    QString group;
    QString value;
    if (const QRegularExpressionMatch m = convert.match(text); m.hasMatch()) {
        group = QStringLiteral("konvertieren in");
        value = m.captured(1);
    } else if (const QRegularExpressionMatch m2 = set.match(text); m2.hasMatch()) {
        group = Dictation::simplified(m2.captured(1));
        value = m2.captured(2);
    } else if (const QRegularExpressionMatch m4 = anyVerb.match(text); m4.hasMatch()) {
        group = Dictation::simplified(m4.captured(1));
        value = m4.captured(2);
    } else if (const QRegularExpressionMatch m3 = named.match(text); m3.hasMatch()) {
        group = Dictation::simplified(m3.captured(1));
        value = m3.captured(2);
    } else {
        return result;
    }
    // The menu names a group may have.
    QStringList parents{group};
    static const QStringList languages{QStringLiteral("sprache"), QStringLiteral("programmiersprache"), QStringLiteral("syntax"),
                                       QStringLiteral("format"), QStringLiteral("dateityp"), QStringLiteral("language"),
                                       QStringLiteral("programming language"), QStringLiteral("file type")};
    static const QStringList encodings{QStringLiteral("kodierung"), QStringLiteral("codierung"), QStringLiteral("encoding"),
                                       QStringLiteral("zeichensatz"), QStringLiteral("zeichenkodierung"), QStringLiteral("charset")};
    static const QStringList conversions{QStringLiteral("konvertieren in"), QStringLiteral("konvertieren zu"),
                                         QStringLiteral("convert to")};
    if (languages.contains(group))
        parents = {QStringLiteral("sprache"), QStringLiteral("language")};
    else if (encodings.contains(group))
        parents = {QStringLiteral("codierung"), QStringLiteral("kodierung"), QStringLiteral("encoding")};
    else if (group == QLatin1String("konvertieren in"))
        parents = conversions;

    std::vector<const MenuCommand *> candidates;
    std::vector<QStringList> names;
    for (const MenuCommand &command : menu) {
        const QStringList parts = pathParts(command.path);
        if (parts.size() < 2)
            continue;
        const QString parent = Dictation::simplified(parts.at(parts.size() - 2));
        bool fits = parents.contains(parent);
        for (const QString &wanted : parents)
            fits = fits || (wanted.size() >= 5 && similarity(parent, wanted) >= 0.8);
        if (!fits)
            continue;
        QString leaf = parts.back();
        const qsizetype bracket = leaf.indexOf(QLatin1Char('('));
        candidates.push_back(&command);
        names.push_back({spokenName(leaf), spokenName(bracket > 0 ? leaf.left(bracket) : leaf)});
    }
    const int index = bestName(spokenName(value), names);
    if (index < 0)
        return result;
    const MenuCommand &command = *candidates[size_t(index)];
    if (command.checkable && command.checked) {
        result.kind = VoiceCommand::Kind::AlreadyDone;
    } else {
        result.kind = VoiceCommand::Kind::Run;
        result.commandId = command.id;
    }
    result.commandPath = command.path;
    return result;
}

VoiceCommand VoiceCommands::findControl(const QString &spoken, const std::vector<DialogControl> &controls)
{
    VoiceCommand result;
    if (controls.empty() || Dictation::isHallucination(spoken))
        return result;
    QString name = Dictation::simplified(clean(spoken));
    static const QStringList prefixes{
        QString::fromUtf8("klicke auf "), QString::fromUtf8("klick auf "), QString::fromUtf8("drücke auf "),
        QString::fromUtf8("drück auf "), QString::fromUtf8("drücke "), QString::fromUtf8("gehe ins feld "),
        QString::fromUtf8("gehe in das feld "), QString::fromUtf8("gehe zum reiter "), QString::fromUtf8("gehe zu "),
        QString::fromUtf8("wechsle zum reiter "), QString::fromUtf8("wechsle zu "), QString::fromUtf8("ins feld "),
        QString::fromUtf8("in das feld "), QString::fromUtf8("zum reiter "), QString::fromUtf8("registerkarte "),
        QString::fromUtf8("reiter "), QString::fromUtf8("feld "), QString::fromUtf8("knopf "), QString::fromUtf8("schaltfläche "),
        QStringLiteral("click on "), QStringLiteral("click "), QStringLiteral("press "), QStringLiteral("go to "),
        QStringLiteral("switch to "), QStringLiteral("field "), QStringLiteral("tab "), QStringLiteral("button ")};
    for (const QString &prefix : prefixes) {
        if (name.startsWith(prefix)) {
            name = name.mid(prefix.size());
            break;
        }
    }
    struct Wanted
    {
        QString name;
        int state;
    };
    std::vector<Wanted> tries{{name, -1}};
    static const QList<QPair<QString, int>> switches{
        {QStringLiteral(" an"), 1},          {QStringLiteral(" ein"), 1},       {QStringLiteral(" einschalten"), 1},
        {QStringLiteral(" aktivieren"), 1},  {QStringLiteral(" on"), 1},        {QStringLiteral(" aus"), 0},
        {QStringLiteral(" ausschalten"), 0}, {QStringLiteral(" deaktivieren"), 0}, {QStringLiteral(" off"), 0}};
    for (const auto &[suffix, state] : switches)
        if (name.endsWith(suffix) && name.size() > suffix.size())
            tries.push_back({name.left(name.size() - suffix.size()), state});
    static const QList<QPair<QString, int>> leading{
        {QStringLiteral("aktiviere "), 1}, {QStringLiteral("deaktiviere "), 0}, {QStringLiteral("enable "), 1},
        {QStringLiteral("disable "), 0},   {QStringLiteral("check "), 1},       {QStringLiteral("uncheck "), 0}};
    for (const auto &[prefix, state] : leading)
        if (name.startsWith(prefix) && name.size() > prefix.size())
            tries.push_back({name.mid(prefix.size()), state});
    if (name == QLatin1String("okay") || name == QLatin1String("o k"))
        tries.push_back({QStringLiteral("ok"), -1});
    const QString stripped = withoutFillers(name);
    if (!stripped.isEmpty() && stripped != name)
        tries.push_back({stripped, -1});
    const QString polite = Dictation::simplified(withoutPoliteness(name));
    if (!polite.isEmpty() && polite != name && polite != stripped)
        tries.push_back({polite, -1});

    std::vector<QString> labels;
    for (const DialogControl &control : controls)
        labels.push_back(Dictation::simplified(control.text));
    const auto finish = [&](int index, int state) {
        const DialogControl &control = controls[size_t(index)];
        if (state >= 0 && control.checked == bool(state)) {
            result.kind = VoiceCommand::Kind::AlreadyDone;
        } else {
            result.kind = VoiceCommand::Kind::Control;
            result.control = index;
            result.state = state;
        }
        result.commandPath = control.text;
        return result;
    };
    const auto usable = [&](size_t i, int state) {
        return controls[i].enabled && (state < 0 || controls[i].type == DialogControl::Type::CheckBox);
    };
    for (const Wanted &wanted : tries) {
        int found = -1;
        int count = 0;
        for (size_t i = 0; i < controls.size(); ++i)
            if (usable(i, wanted.state) && labels[i] == wanted.name && found != int(i)) {
                if (found < 0 || labels[size_t(found)] != labels[i] || controls[size_t(found)].type != controls[i].type)
                    ++count;
                if (found < 0)
                    found = int(i);
            }
        if (count == 1)
            return finish(found, wanted.state);
    }
    for (const Wanted &wanted : tries) {
        if (wanted.name.size() < 4)
            continue;
        std::vector<QStringList> names;
        for (size_t i = 0; i < controls.size(); ++i)
            names.push_back(usable(i, wanted.state) ? QStringList{labels[i]} : QStringList{});
        const int index = bestName(wanted.name, names);
        if (index >= 0)
            return finish(index, wanted.state);
    }
    return result;
}

VoiceCommand VoiceCommands::findMenuCommand(const QString &spoken, const std::vector<MenuCommand> &menu)
{
    VoiceCommand result;
    QString name = Dictation::simplified(spoken);
    // "Führe Speichern aus", "Befehl Speichern", "Run Save".
    static const QStringList prefixes{QString::fromUtf8("führe "), QStringLiteral("befehl "), QString::fromUtf8("menü "),
                                      QString::fromUtf8("menüpunkt "), QStringLiteral("klicke auf "), QStringLiteral("klick auf "),
                                      QStringLiteral("run "), QStringLiteral("command "), QStringLiteral("click ")};
    bool run = false;
    for (const QString &prefix : prefixes) {
        if (name.startsWith(prefix)) {
            name = name.mid(prefix.size());
            run = true;
            break;
        }
    }
    if (name.endsWith(QLatin1String(" ausführen")))
        name.chop(10);
    else if (run && name.endsWith(QLatin1String(" aus")))
        name.chop(4);
    if (name.isEmpty())
        return result;

    struct Entry
    {
        const MenuCommand *command;
        QString name; // the last part of the path
        QString path; // the whole path
    };
    std::vector<Entry> entries;
    for (const MenuCommand &command : menu) {
        QString last = command.path;
        const qsizetype at = std::max(last.lastIndexOf(QChar(0x203A)), last.lastIndexOf(QLatin1Char('>')));
        if (at >= 0)
            last = last.mid(at + 1);
        entries.push_back({&command, Dictation::simplified(last), Dictation::simplified(command.path)});
    }

    // A switch: "Zeilenumbruch an", "Word wrap off".
    struct Wanted
    {
        QString name;
        int state; // -1: run it; 0/1: switch off/on
    };
    std::vector<Wanted> tries{{name, -1}};
    static const QList<QPair<QString, int>> switches{
        {QStringLiteral(" an"), 1},          {QStringLiteral(" ein"), 1},       {QStringLiteral(" einschalten"), 1},
        {QStringLiteral(" aktivieren"), 1},  {QStringLiteral(" on"), 1},        {QStringLiteral(" aus"), 0},
        {QStringLiteral(" ausschalten"), 0}, {QStringLiteral(" deaktivieren"), 0}, {QStringLiteral(" off"), 0}};
    for (const auto &[suffix, state] : switches)
        if (name.endsWith(suffix) && name.size() > suffix.size())
            tries.push_back({name.left(name.size() - suffix.size()), state});
    // What people say for a command whose menu text is short or different ("Neu").
    static const QHash<QString, QStringList> aliases{
        {QStringLiteral("neues dokument"), {QStringLiteral("neu")}},
        {QStringLiteral("neue datei"), {QStringLiteral("neu")}},
        {QStringLiteral("neuer tab"), {QStringLiteral("neu")}},
        {QStringLiteral("new document"), {QStringLiteral("new")}},
        {QStringLiteral("new file"), {QStringLiteral("new")}},
        {QStringLiteral("new tab"), {QStringLiteral("new")}},
        {QString::fromUtf8("alles auswählen"), {QStringLiteral("alles markieren")}},
        {QStringLiteral("alles markieren"), {QString::fromUtf8("alles auswählen")}},
        {QStringLiteral("select everything"), {QStringLiteral("select all")}},
        {QString::fromUtf8("rückgängig machen"), {QString::fromUtf8("rückgängig")}},
        {QStringLiteral("wiederherstellen"), {QStringLiteral("wiederholen")}},
        {QStringLiteral("markierung kopieren"), {QStringLiteral("kopieren")}},
    };
    for (const QString &target : aliases.value(name))
        tries.push_back({target, -1});
    const QString stripped = withoutFillers(name);
    if (!stripped.isEmpty() && stripped != name)
        tries.push_back({stripped, -1});

    const auto finish = [&](const Entry &entry, int state) {
        if (state >= 0 && entry.command->checkable && entry.command->checked == bool(state)) {
            result.kind = VoiceCommand::Kind::AlreadyDone;
        } else {
            result.kind = VoiceCommand::Kind::Run;
            result.commandId = entry.command->id;
        }
        result.commandPath = entry.command->path;
        return result;
    };
    // Exact: the name or the whole path; enabled ones win, several left: ask which.
    for (const Wanted &wanted : tries) {
        std::vector<const Entry *> exact;
        for (const Entry &entry : entries)
            if ((entry.name == wanted.name || entry.path == wanted.name) && (wanted.state < 0 || entry.command->checkable))
                exact.push_back(&entry);
        if (exact.size() > 1) {
            std::vector<const Entry *> enabled;
            std::copy_if(exact.begin(), exact.end(), std::back_inserter(enabled), [](const Entry *e) { return e->command->enabled; });
            if (!enabled.empty())
                exact = enabled;
        }
        if (exact.size() == 1)
            return finish(*exact.front(), wanted.state);
        if (exact.size() > 1) {
            result.kind = VoiceCommand::Kind::Ambiguous;
            for (const Entry *entry : exact)
                result.candidates << entry->command->path;
            return result;
        }
    }
    // Close: "Speichere" for "Speichern", a word misheard. Only clear winners.
    const Entry *best = nullptr;
    int bestState = -1;
    double bestScore = 0.0;
    double second = 0.0;
    for (const Wanted &wanted : tries) {
        if (wanted.name.size() < 4)
            continue;
        for (const Entry &entry : entries) {
            if (!entry.command->enabled || (wanted.state >= 0 && !entry.command->checkable))
                continue;
            const double score = std::max(similarity(entry.name, wanted.name), similarity(entry.path, wanted.name));
            if (score > bestScore) {
                if (!best || best->command != entry.command)
                    second = bestScore;
                best = &entry;
                bestScore = score;
                bestState = wanted.state;
            } else if (score > second && best && best->command != entry.command) {
                second = score;
            }
        }
    }
    if (best && bestScore >= 0.8 && bestScore - second >= 0.05)
        return finish(*best, bestState);
    return result;
}

QString VoiceCommands::commandVocabulary(const QString &language)
{
    if (language.startsWith(QLatin1String("de")))
        return QString::fromUtf8("Befehle: Kopieren. Einfügen. Ausschneiden. Speichern. Rückgängig. Wiederholen. Alles markieren. "
                                 "Wort markieren. Zeile markieren. Suche nach. Zähle. Neu. Schließen. Diktat starten. "
                                 "Setze Sprache auf.");
    return QStringLiteral("Commands: Copy. Paste. Cut. Save. Undo. Redo. Select all. Select word. Select line. Find. Count. "
                          "New. Close. Start dictation.");
}

double VoiceCommands::similarity(const QString &a, const QString &b)
{
    return speech::similarity(a, b);
}

VoiceCommand VoiceCommands::fromCustom(const CustomMatch &match, const std::vector<MenuCommand> &menu)
{
    VoiceCommand result;
    if (!match.command)
        return result;
    const CustomCommand &custom = *match.command;
    switch (custom.action) {
    case CustomCommand::Action::Command: {
        const QString wanted = CustomCommands::fillIn(custom.command, match.values);
        for (const MenuCommand &command : menu) {
            if (command.id == wanted) {
                result.kind = VoiceCommand::Kind::Run;
                result.commandId = command.id;
                result.commandPath = command.path;
                return result;
            }
        }
        result = findMenuCommand(wanted, menu);
        if (result.kind == VoiceCommand::Kind::None)
            result.text = wanted;
        return result;
    }
    case CustomCommand::Action::Steps:
        result.kind = VoiceCommand::Kind::Sequence;
        for (const QString &step : custom.steps) {
            const QString words = CustomCommands::fillIn(step, match.values);
            VoiceCommand parsed = parse(words, menu); // without own commands: no loops
            if (parsed.kind == VoiceCommand::Kind::None)
                parsed.text = words;
            result.steps.push_back(std::move(parsed));
        }
        return result;
    case CustomCommand::Action::Insert:
        result.kind = VoiceCommand::Kind::Insert;
        result.text = CustomCommands::fillIn(custom.text, match.values);
        return result;
    case CustomCommand::Action::Plugin:
        result.kind = VoiceCommand::Kind::PluginCommand;
        result.commandId = custom.command;
        result.control = custom.provider;
        result.values = match.values;
        return result;
    }
    return result;
}

VoiceCommand VoiceCommands::parse(const QString &spoken, const std::vector<MenuCommand> &menu,
                                  const std::vector<CustomCommand> &custom, const QString &language)
{
    static const QRegularExpression separators(
        QStringLiteral("\\s*(?:[,;.]|\\s(?:und\\s+dann|und\\s+danach|dann|danach|und|and\\s+then|then|and))\\s+"), kOptions);
    const QStringList parts = clean(spoken).split(separators, Qt::SkipEmptyParts);
    if (parts.size() > 1) {
        VoiceCommand sequence;
        sequence.kind = VoiceCommand::Kind::Sequence;
        for (const QString &part : parts) {
            VoiceCommand step = parseOne(part, menu, custom, language);
            using Kind = VoiceCommand::Kind;
            // Steps that leave the commands (or need a question) do not belong in a row.
            if (step.kind == Kind::None || step.kind == Kind::Ambiguous || step.kind == Kind::StopListening
                || step.kind == Kind::StartDictation) {
                sequence.steps.clear();
                break;
            }
            sequence.steps.push_back(std::move(step));
        }
        if (!sequence.steps.empty())
            return sequence;
    }
    return parseOne(spoken, menu, custom, language);
}

VoiceCommand VoiceCommands::parseOne(const QString &spoken, const std::vector<MenuCommand> &menu,
                                     const std::vector<CustomCommand> &custom, const QString &language)
{
    VoiceCommand command;
    if (Dictation::isHallucination(spoken))
        return command;
    const QString text = clean(spoken);
    // The user's own commands first: their words win.
    if (!custom.empty()) {
        CustomMatch own = CustomCommands::match(text, custom, language, false);
        if (!own.command)
            own = CustomCommands::match(withoutPoliteness(text), custom, language, false);
        if (own.command)
            return fromCustom(own, menu);
    }
    // "Bitte speichern", "Kannst du endlich die Sprache auf Markdown setzen?": without those
    // words first, as said when that finds nothing.
    if (const QString polite = withoutPoliteness(text); !polite.isEmpty() && polite != text) {
        VoiceCommand withoutThem = parseOne(polite, menu, custom, language);
        if (withoutThem.kind != VoiceCommand::Kind::None)
            return withoutThem;
    }
    const QString plain = Dictation::simplified(text);
    static const QRegularExpression startDictation(
        QString::fromUtf8("^(?:(?:starte|start|beginne|beginnen|beginnet|beginnend|begin|starten|anfangen|fange)\\s+(?:das\\s+|mit\\s+(?:dem\\s+)?)?)?"
                          "(?:diktat|zitat|diktieren|dictation|transkript|transcript)"
                          "(?:\\s+(?:starten|beginnen|anfangen|an|start|begin))?$"),
        kOptions);
    if (startDictation.match(plain).hasMatch()
        || isOneOf(plain, {"start the transcript", "start dictating", "starte das diktieren", "beginne zu diktieren"})) {
        command.kind = VoiceCommand::Kind::StartDictation;
        return command;
    }
    if (isOneOf(plain, {"befehle beenden", "sprachbefehle beenden", "beende befehle", "beende die sprachbefehle", "mikrofon aus",
                        "stop listening", "microphone off", "stop commands", "end commands"})) {
        command.kind = VoiceCommand::Kind::StopListening;
        return command;
    }
    if (VoiceCommand edit = textEdit(text); edit.kind != VoiceCommand::Kind::None)
        return edit;
    if (isOneOf(plain, {"neue zeile", "neue zeilen", "nächste zeile", "zeile einfügen", "zeilenumbruch", "zeilen und bruch",
                        "new line", "next line", "line break"})) {
        command.kind = VoiceCommand::Kind::NewLine;
        command.level = 1;
        return command;
    }
    if (isOneOf(plain, {"wort markieren", "markiere das wort", "markiere wort", "wort auswählen", "wähle das wort aus",
                        "select word", "select the word"})) {
        command.kind = VoiceCommand::Kind::SelectWord;
        return command;
    }
    if (isOneOf(plain, {"zeile markieren", "markiere die zeile", "markiere zeile", "zeile auswählen", "wähle die zeile aus",
                        "select line", "select the line"})) {
        command.kind = VoiceCommand::Kind::SelectLine;
        return command;
    }
    if (isOneOf(plain, {"neuer absatz", "absatz", "new paragraph", "paragraph"})) {
        command.kind = VoiceCommand::Kind::NewLine;
        command.level = 2;
        return command;
    }
    // "Setze Kodierung auf UTF-8", "Stelle Sprache auf C++".
    if (VoiceCommand set = setTo(text, menu); set.kind != VoiceCommand::Kind::None)
        return set;
    // A menu command by its exact name first: "Suchen" opens the Find dialog, "Alles auswählen".
    VoiceCommand fromMenu = findMenuCommand(text, menu);
    if (fromMenu.kind != VoiceCommand::Kind::None && fromMenu.kind != VoiceCommand::Kind::Ambiguous) {
        // Only exact names here; close ones come after the grammar.
        const QString name = Dictation::simplified(fromMenu.commandPath);
        if (name.endsWith(plain) || plain.endsWith(name) || fromMenu.kind == VoiceCommand::Kind::AlreadyDone)
            return fromMenu;
    }
    // Other plugins' commands, after w+'s own phrases and exact menu names.
    if (!custom.empty()) {
        CustomMatch other = CustomCommands::match(text, custom, language, true);
        if (!other.command)
            other = CustomCommands::match(withoutPoliteness(text), custom, language, true);
        if (other.command)
            return fromCustom(other, menu);
    }
    for (const VoiceCommand &grammar : {findOrCount(text), heading(text), property(text)})
        if (grammar.kind != VoiceCommand::Kind::None)
            return grammar;
    return fromMenu;
}

// ---------------------------------------------------------------- snippets

namespace {

QStringList words(const QString &text)
{
    static const QRegularExpression separators(QStringLiteral("[^\\p{L}\\p{N}]+"), kOptions);
    QStringList list = text.split(separators, Qt::SkipEmptyParts);
    return list;
}

// "int", "string", "bool", "double", or the spoken type itself.
QString canonicalType(const QString &spoken, const QString &name)
{
    const QString t = spoken.toLower();
    if (t.isEmpty()) {
        // Nothing said: guess from the name ("Count" is a number, "IsVisible" a switch).
        const QStringList w = words(name);
        const QString first = w.isEmpty() ? QString() : w.front().toLower();
        const QString last = w.isEmpty() ? QString() : w.back().toLower();
        static const QStringList numbers{QStringLiteral("count"), QStringLiteral("anzahl"), QStringLiteral("number"),
                                         QStringLiteral("nummer"), QStringLiteral("index"), QStringLiteral("size"),
                                         QStringLiteral("length"), QString::fromUtf8("länge"), QStringLiteral("id"),
                                         QStringLiteral("age"), QStringLiteral("alter"), QStringLiteral("total")};
        static const QStringList switches{QStringLiteral("is"), QStringLiteral("has"), QStringLiteral("can"),
                                          QStringLiteral("ist"), QStringLiteral("hat"), QStringLiteral("enabled")};
        if (numbers.contains(last))
            return QStringLiteral("int");
        if (switches.contains(first) || last == QLatin1String("enabled") || last == QLatin1String("visible"))
            return QStringLiteral("bool");
        return QStringLiteral("string");
    }
    if (QStringList{"int", "integer", "ganzzahl", "zahl", "nummer", "long"}.contains(t))
        return QStringLiteral("int");
    if (QStringList{"string", "text", "zeichenkette", "str"}.contains(t))
        return QStringLiteral("string");
    if (QStringList{"bool", "boolean", "wahrheitswert", "flag", "schalter"}.contains(t))
        return QStringLiteral("bool");
    if (QStringList{"double", "float", "kommazahl", "dezimalzahl", "decimal", "real"}.contains(t))
        return QStringLiteral("double");
    return spoken;
}

QString typeIn(const QString &language, const QString &canonical)
{
    static const QHash<QString, QHash<QString, QString>> names{
        {QStringLiteral("csharp"), {{"int", "int"}, {"string", "string"}, {"bool", "bool"}, {"double", "double"}}},
        {QStringLiteral("java"), {{"int", "int"}, {"string", "String"}, {"bool", "boolean"}, {"double", "double"}}},
        {QStringLiteral("cpp"), {{"int", "int"}, {"string", "std::string"}, {"bool", "bool"}, {"double", "double"}}},
        {QStringLiteral("php"), {{"int", "int"}, {"string", "string"}, {"bool", "bool"}, {"double", "float"}}},
        {QStringLiteral("typescript"), {{"int", "number"}, {"string", "string"}, {"bool", "boolean"}, {"double", "number"}}},
        {QStringLiteral("vbnet"), {{"int", "Integer"}, {"string", "String"}, {"bool", "Boolean"}, {"double", "Double"}}},
    };
    return names.value(language).value(canonical, canonical);
}

// TypeScript's field initializer (strict mode wants one): " = 0", or "!" (assigned elsewhere).
QString initialValue(const QString &type)
{
    if (type == QLatin1String("number"))
        return QStringLiteral(" = 0");
    if (type == QLatin1String("string"))
        return QStringLiteral(" = ''");
    if (type == QLatin1String("boolean"))
        return QStringLiteral(" = false");
    return QStringLiteral("!");
}

} // namespace

QString Snippets::pascalCase(const QString &text)
{
    QString out;
    for (const QString &word : words(text))
        out += word.left(1).toUpper() + word.mid(1);
    return out;
}

QString Snippets::camelCase(const QString &text)
{
    const QString pascal = pascalCase(text);
    return pascal.left(1).toLower() + pascal.mid(1);
}

QString Snippets::snakeCase(const QString &text)
{
    // Words, and the capitals inside a spoken "MaxCount".
    QStringList parts;
    for (const QString &word : words(text)) {
        QString part;
        for (qsizetype i = 0; i < word.size(); ++i) {
            if (i > 0 && word[i].isUpper() && word[i - 1].isLower()) {
                parts << part;
                part.clear();
            }
            part += word[i].toLower();
        }
        parts << part;
    }
    return parts.join(QLatin1Char('_'));
}

QString Snippets::emphasis(const QString &formatId, const QString &style, const QString &text)
{
    static const QHash<QString, QPair<QString, QString>> markdown{
        {QStringLiteral("bold"), {QStringLiteral("**"), QStringLiteral("**")}},
        {QStringLiteral("italic"), {QStringLiteral("*"), QStringLiteral("*")}},
        {QStringLiteral("underline"), {QStringLiteral("<u>"), QStringLiteral("</u>")}},
        {QStringLiteral("strike"), {QStringLiteral("~~"), QStringLiteral("~~")}}};
    static const QHash<QString, QPair<QString, QString>> html{
        {QStringLiteral("bold"), {QStringLiteral("<b>"), QStringLiteral("</b>")}},
        {QStringLiteral("italic"), {QStringLiteral("<i>"), QStringLiteral("</i>")}},
        {QStringLiteral("underline"), {QStringLiteral("<u>"), QStringLiteral("</u>")}},
        {QStringLiteral("strike"), {QStringLiteral("<s>"), QStringLiteral("</s>")}}};
    static const QHash<QString, QPair<QString, QString>> latex{
        {QStringLiteral("bold"), {QStringLiteral("\\textbf{"), QStringLiteral("}")}},
        {QStringLiteral("italic"), {QStringLiteral("\\textit{"), QStringLiteral("}")}},
        {QStringLiteral("underline"), {QStringLiteral("\\underline{"), QStringLiteral("}")}},
        {QStringLiteral("strike"), {QStringLiteral("\\sout{"), QStringLiteral("}")}}};
    const QHash<QString, QPair<QString, QString>> *marks = nullptr;
    if (formatId == QLatin1String("markdown"))
        marks = &markdown;
    else if (formatId == QLatin1String("html") || formatId == QLatin1String("xml"))
        marks = &html;
    else if (formatId == QLatin1String("latex"))
        marks = &latex;
    if (!marks || !marks->contains(style))
        return {};
    const QPair<QString, QString> pair = marks->value(style);
    return pair.first + text + pair.second;
}

QString Snippets::heading(const QString &formatId, const QString &text, int level)
{
    level = std::clamp(level, 1, 6);
    if (formatId == QLatin1String("markdown"))
        return QString(level, QLatin1Char('#')) + QLatin1Char(' ') + text;
    if (formatId == QLatin1String("html") || formatId == QLatin1String("xml"))
        return QStringLiteral("<h%1>%2</h%1>").arg(level).arg(text.toHtmlEscaped());
    if (formatId == QLatin1String("latex")) {
        static const char *const commands[] = {"section", "subsection", "subsubsection", "paragraph", "subparagraph", "subparagraph"};
        return QStringLiteral("\\%1{%2}").arg(QLatin1String(commands[level - 1]), text);
    }
    return text;
}

QString Snippets::property(const QString &formatId, const QString &spoken, const QString &spokenType, bool getter, bool setter)
{
    const QString pascal = pascalCase(spoken);
    const QString camel = camelCase(spoken);
    if (pascal.isEmpty())
        return {};
    const QString canonical = canonicalType(spokenType, spoken);
    const QString type = typeIn(formatId, canonical);
    QStringList lines;
    if (formatId == QLatin1String("csharp")) {
        const QString accessors = getter && setter ? QStringLiteral("get; set;") : getter ? QStringLiteral("get;") : QStringLiteral("set;");
        return QStringLiteral("public %1 %2 { %3 }").arg(type, pascal, accessors);
    }
    if (formatId == QLatin1String("vbnet"))
        return QStringLiteral("Public %1Property %2 As %3").arg(getter && !setter ? QStringLiteral("ReadOnly ") : QString(), pascal, type);
    if (formatId == QLatin1String("java")) {
        lines << QStringLiteral("private %1 %2;").arg(type, camel);
        if (getter) {
            const bool isBool = type == QLatin1String("boolean");
            lines << QString() << QStringLiteral("public %1 %2%3() {").arg(type, isBool ? QStringLiteral("is") : QStringLiteral("get"), pascal)
                  << QStringLiteral("    return %1;").arg(camel) << QStringLiteral("}");
        }
        if (setter)
            lines << QString() << QStringLiteral("public void set%1(%2 %3) {").arg(pascal, type, camel)
                  << QStringLiteral("    this.%1 = %1;").arg(camel) << QStringLiteral("}");
        return lines.join(QLatin1Char('\n'));
    }
    if (formatId == QLatin1String("cpp")) {
        // Small types by value, others by const reference: "const std::string &name() const".
        const bool byReference = !QStringList{"int", "bool", "double"}.contains(type);
        const QString passed = byReference ? QStringLiteral("const %1 &").arg(type) : type + QLatin1Char(' ');
        if (getter)
            lines << QStringLiteral("%1%2() const { return m_%2; }").arg(passed, camel);
        if (setter)
            lines << QStringLiteral("void set%1(%2value) { m_%3 = value; }").arg(pascal, passed, camel);
        lines << QStringLiteral("%1 m_%2{};").arg(type, camel);
        return lines.join(QLatin1Char('\n'));
    }
    if (formatId == QLatin1String("php")) {
        lines << QStringLiteral("private %1 $%2;").arg(type, camel);
        if (getter)
            lines << QString() << QStringLiteral("public function get%1(): %2").arg(pascal, type) << QStringLiteral("{")
                  << QStringLiteral("    return $this->%1;").arg(camel) << QStringLiteral("}");
        if (setter)
            lines << QString() << QStringLiteral("public function set%1(%2 $%3): void").arg(pascal, type, camel) << QStringLiteral("{")
                  << QStringLiteral("    $this->%1 = $%1;").arg(camel) << QStringLiteral("}");
        return lines.join(QLatin1Char('\n'));
    }
    if (formatId == QLatin1String("javascript") || formatId == QLatin1String("typescript")) {
        const bool typed = formatId == QLatin1String("typescript");
        const QString field = typed ? QStringLiteral("_") + camel : QStringLiteral("#") + camel;
        if (!typed) {
            lines << field + QLatin1Char(';');
        } else {
            const QString initial = initialValue(type);
            if (initial == QLatin1String("!"))
                lines << QStringLiteral("private %1!: %2;").arg(field, type);
            else
                lines << QStringLiteral("private %1: %2%3;").arg(field, type, initial);
        }
        if (getter)
            lines << QString() << QStringLiteral("get %1()%2 {").arg(camel, typed ? QStringLiteral(": ") + type : QString())
                  << QStringLiteral("    return this.%1;").arg(field) << QStringLiteral("}");
        if (setter)
            lines << QString() << QStringLiteral("set %1(value%2) {").arg(camel, typed ? QStringLiteral(": ") + type : QString())
                  << QStringLiteral("    this.%1 = value;").arg(field) << QStringLiteral("}");
        return lines.join(QLatin1Char('\n'));
    }
    if (formatId == QLatin1String("python")) {
        const QString snake = snakeCase(spoken);
        lines << QStringLiteral("@property") << QStringLiteral("def %1(self):").arg(snake) << QStringLiteral("    return self._%1").arg(snake);
        if (setter)
            lines << QString() << QStringLiteral("@%1.setter").arg(snake) << QStringLiteral("def %1(self, value):").arg(snake)
                  << QStringLiteral("    self._%1 = value").arg(snake);
        return lines.join(QLatin1Char('\n'));
    }
    return {};
}

} // namespace speech

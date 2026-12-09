#include "Translations.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QHash>
#include <QLibraryInfo>
#include <QLocale>
#include <QRegularExpression>
#include <QTranslator>
#include <QXmlStreamReader>

#include <algorithm>

namespace wplus {

namespace {

QString &userFolder()
{
    static QString folder;
    return folder;
}

// The languages that come with w+. Native names are deliberately not translated.
const std::vector<std::pair<QString, QString>> &shippedLanguages()
{
    static const std::vector<std::pair<QString, QString>> languages = {
        {QStringLiteral("en"), QStringLiteral("English")},  {QStringLiteral("de"), QStringLiteral("Deutsch")},
        {QStringLiteral("es"), QStringLiteral("Español")},  {QStringLiteral("fr"), QStringLiteral("Français")},
        {QStringLiteral("it"), QStringLiteral("Italiano")}, {QStringLiteral("pl"), QStringLiteral("Polski")},
        {QStringLiteral("ru"), QStringLiteral("Русский")},  {QStringLiteral("ja"), QStringLiteral("日本語")},
        {QStringLiteral("zh_CN"), QStringLiteral("简体中文")}, {QStringLiteral("zh_TW"), QStringLiteral("繁體中文")},
        {QStringLiteral("da"), QStringLiteral("Dansk")},    {QStringLiteral("nl"), QStringLiteral("Nederlands")}};
    return languages;
}

QString nativeName(const QString &code)
{
    QString name = QLocale(code).nativeLanguageName();
    if (name.isEmpty())
        return code;
    // "português (Brasil)": the territory too when the code names one.
    if (code.contains(QLatin1Char('_')) || code.contains(QLatin1Char('-'))) {
        const QString territory = QLocale(code).nativeTerritoryName();
        if (!territory.isEmpty())
            name += QStringLiteral(" (%1)").arg(territory);
    }
    name[0] = name[0].toUpper();
    return name;
}

// A .ts file read as it is: what Qt Linguist and lrelease work with, so the user's own translation
// needs no tools. Unfinished, vanished and obsolete entries are left out (English is shown).
class TsTranslator : public QTranslator
{
public:
    bool load(const QString &file, const QString &language)
    {
        QFile ts(file);
        if (!ts.open(QIODevice::ReadOnly))
            return false;
        m_language = language;
        QXmlStreamReader xml(&ts);
        QString context;
        while (!xml.atEnd()) {
            if (xml.readNext() != QXmlStreamReader::StartElement)
                continue;
            if (xml.name() == QLatin1String("name")) {
                context = xml.readElementText();
            } else if (xml.name() == QLatin1String("message")) {
                readMessage(xml, context);
            }
        }
        return !xml.hasError() && !m_texts.isEmpty();
    }

    QString translate(const char *context, const char *sourceText, const char *disambiguation, int n) const override
    {
        const auto found = m_texts.constFind(key(QString::fromUtf8(context), QString::fromUtf8(sourceText),
                                                 QString::fromUtf8(disambiguation)));
        if (found == m_texts.constEnd() || found->isEmpty())
            return {};
        if (n < 0 || found->size() == 1)
            return found->first();
        return found->value(std::min<int>(pluralForm(m_language, n), int(found->size()) - 1));
    }

    bool isEmpty() const override { return m_texts.isEmpty(); }

private:
    static QString key(const QString &context, const QString &source, const QString &comment)
    {
        return context + QChar(4) + source + QChar(4) + comment;
    }

    void readMessage(QXmlStreamReader &xml, const QString &context)
    {
        QString source;
        QString comment;
        QStringList forms;
        bool usable = false;
        while (xml.readNextStartElement()) {
            if (xml.name() == QLatin1String("source")) {
                source = xml.readElementText();
            } else if (xml.name() == QLatin1String("comment")) {
                comment = xml.readElementText();
            } else if (xml.name() == QLatin1String("translation")) {
                const QString type = xml.attributes().value(QLatin1String("type")).toString();
                usable = type.isEmpty();
                QString text; // a plain translation; plural ones are <numerusform> elements
                while (!xml.atEnd()) {
                    xml.readNext();
                    if (xml.isEndElement() && xml.name() == QLatin1String("translation"))
                        break;
                    if (xml.isStartElement() && xml.name() == QLatin1String("numerusform"))
                        forms << xml.readElementText();
                    else if (xml.isStartElement())
                        xml.skipCurrentElement();
                    else if (xml.isCharacters())
                        text += xml.text();
                }
                if (forms.isEmpty())
                    forms << text;
            } else {
                xml.skipCurrentElement();
            }
        }
        forms.removeIf([](const QString &form) { return form.isEmpty(); });
        if (usable && !forms.isEmpty())
            m_texts.insert(key(context, source, comment), forms);
    }

    QString m_language;
    QHash<QString, QStringList> m_texts;
};

} // namespace

std::vector<std::pair<QString, QString>> availableLanguages()
{
    auto languages = shippedLanguages();
    const QString folder = userFolder();
    if (folder.isEmpty())
        return languages;
    static const QRegularExpression name(QStringLiteral("^wplus_(.+)\\.(ts|qm)$"));
    for (const QString &file : QDir(folder).entryList({QStringLiteral("wplus_*.ts"), QStringLiteral("wplus_*.qm")},
                                                       QDir::Files, QDir::Name)) {
        const QString code = name.match(file).captured(1);
        if (!isLanguageCode(code))
            continue;
        if (std::none_of(languages.begin(), languages.end(), [&](const auto &l) { return l.first == code; }))
            languages.emplace_back(code, nativeName(code));
    }
    return languages;
}

void setUserTranslationFolder(const QString &folder)
{
    userFolder() = folder;
}

QString userTranslationFolder()
{
    return userFolder();
}

bool isLanguageCode(const QString &code)
{
    static const QRegularExpression pattern(QStringLiteral("^[a-z]{2,3}([_-][A-Za-z]{2,4})?$"));
    return pattern.match(code).hasMatch();
}

QString resolveLanguage(const QString &setting)
{
    if (!setting.isEmpty())
        return setting;
    QStringList codes;
    for (const auto &[available, name] : availableLanguages())
        codes << available;
    for (const QString &uiLanguage : QLocale::system().uiLanguages()) {
        const QString code = matchUiLanguage(uiLanguage, codes);
        if (!code.isEmpty())
            return code;
    }
    return QStringLiteral("en");
}

QString matchUiLanguage(const QString &uiLanguage, const QStringList &available)
{
    const QStringList parts = QString(uiLanguage).replace(QLatin1Char('_'), QLatin1Char('-')).split(QLatin1Char('-'));
    const QString base = parts.value(0).toLower();
    QString region;
    QString script;
    for (int i = 1; i < parts.size(); ++i) {
        if (parts[i].size() == 4)
            script = parts[i].toLower();
        else if (parts[i].size() == 2)
            region = parts[i].toUpper();
    }
    if (base == QLatin1String("zh")) {
        const bool traditional = script == QLatin1String("hant")
            || (script.isEmpty() && (region == QLatin1String("TW") || region == QLatin1String("HK") || region == QLatin1String("MO")));
        const QString code = traditional ? QStringLiteral("zh_TW") : QStringLiteral("zh_CN");
        if (available.contains(code))
            return code;
    }
    if (!region.isEmpty() && available.contains(base + QLatin1Char('_') + region))
        return base + QLatin1Char('_') + region;
    return available.contains(base) ? base : QString();
}

int pluralForm(const QString &language, int n)
{
    const QString code = language.section(QLatin1Char('_'), 0, 0).section(QLatin1Char('-'), 0, 0);
    static const QStringList oneForm = {QStringLiteral("ja"), QStringLiteral("zh"), QStringLiteral("ko"),
                                        QStringLiteral("vi"), QStringLiteral("th"), QStringLiteral("id"),
                                        QStringLiteral("ms")};
    if (oneForm.contains(code))
        return 0;
    if (code == QLatin1String("fr") || language == QLatin1String("pt_BR"))
        return n < 2 ? 0 : 1;
    const int ten = n % 10;
    const int hundred = n % 100;
    const bool fewEnding = ten >= 2 && ten <= 4 && (hundred < 10 || hundred >= 20);
    if (code == QLatin1String("pl"))
        return n == 1 ? 0 : fewEnding ? 1 : 2;
    static const QStringList slavic = {QStringLiteral("ru"), QStringLiteral("uk"), QStringLiteral("be"),
                                       QStringLiteral("sr"), QStringLiteral("hr"), QStringLiteral("bs")};
    if (slavic.contains(code))
        return ten == 1 && hundred != 11 ? 0 : fewEnding ? 1 : 2;
    if (code == QLatin1String("cs") || code == QLatin1String("sk"))
        return n == 1 ? 0 : (n >= 2 && n <= 4) ? 1 : 2;
    return n == 1 ? 0 : 1;
}

std::unique_ptr<QTranslator> loadTsTranslation(const QString &file, const QString &language)
{
    auto translator = std::make_unique<TsTranslator>();
    if (!translator->load(file, language))
        return nullptr;
    return translator;
}

std::unique_ptr<QTranslator> loadUserTranslation(const QString &base, const QString &language)
{
    const QString folder = userFolder();
    if (folder.isEmpty())
        return nullptr;
    const QString stem = QStringLiteral("%1/%2_%3").arg(folder, base, language);
    auto qm = std::make_unique<QTranslator>();
    if (QFile::exists(stem + QStringLiteral(".qm")) && qm->load(stem + QStringLiteral(".qm")))
        return qm;
    if (QFile::exists(stem + QStringLiteral(".ts")))
        return loadTsTranslation(stem + QStringLiteral(".ts"), language);
    return nullptr;
}

namespace {

QString &languageInUse()
{
    static QString language = QStringLiteral("en");
    return language;
}

} // namespace

QString currentLanguage()
{
    return languageInUse();
}

void setCurrentLanguage(const QString &language)
{
    languageInUse() = language.isEmpty() ? QStringLiteral("en") : language;
}

QString installTranslations(const QString &setting)
{
    const QString language = resolveLanguage(setting);
    setCurrentLanguage(language);

    // The user's own file wins over the one that comes with w+ (corrections); also for
    // English, which needs none.
    if (auto user = loadUserTranslation(QStringLiteral("wplus"), language)) {
        QCoreApplication::installTranslator(user.get());
        user.release()->setParent(QCoreApplication::instance());
    } else if (language != QLatin1String("en")) {
        auto *own = new QTranslator(QCoreApplication::instance());
        if (own->load(QStringLiteral(":/i18n/wplus_%1.qm").arg(language)))
            QCoreApplication::installTranslator(own);
    }
    if (language == QLatin1String("en"))
        return language;

    // Qt's own texts. qt_<lang>.qm is the catalog windeployqt puts into qt/translations next to
    // the executable; in a Qt installation it refers to qtbase_<lang>.qm and friends.
    auto *qt = new QTranslator(QCoreApplication::instance());
    const QStringList directories = {QCoreApplication::applicationDirPath() + QStringLiteral("/qt/translations"),
                                     QLibraryInfo::path(QLibraryInfo::TranslationsPath)};
    for (const QString &directory : directories) {
        if (qt->load(QStringLiteral("qt_%1").arg(language), directory)) {
            QCoreApplication::installTranslator(qt);
            break;
        }
    }
    return language;
}

} // namespace wplus

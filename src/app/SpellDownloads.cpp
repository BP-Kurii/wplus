#include "SpellDownloads.h"

#include "SpellDictionaries.h"

#include <QDir>
#include <QFile>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QUrl>

namespace wplus {

SpellDownloads::SpellDownloads(const QString &dataDirectory, QObject *parent)
    : QObject(parent)
    , m_dataDirectory(dataDirectory)
    , m_source(defaultSource())
{
}

SpellDownloads::~SpellDownloads() = default;

QString SpellDownloads::defaultSource()
{
    return QStringLiteral("https://raw.githubusercontent.com/wooorm/dictionaries/main/dictionaries/%1/");
}

QStringList SpellDownloads::catalog()
{
    // The folders of github.com/wooorm/dictionaries (2026-11-15). No Chinese: it has no
    // Hunspell dictionary (no spelling in that sense, no spaces between words).
    return {QStringLiteral("bg"),    QStringLiteral("br"),    QStringLiteral("ca"),    QStringLiteral("cs"),
            QStringLiteral("cy"),    QStringLiteral("da"),    QStringLiteral("de"),    QStringLiteral("de-AT"),
            QStringLiteral("de-CH"), QStringLiteral("el"),    QStringLiteral("en"),    QStringLiteral("en-AU"),
            QStringLiteral("en-CA"), QStringLiteral("en-GB"), QStringLiteral("en-ZA"), QStringLiteral("eo"),
            QStringLiteral("es"),    QStringLiteral("es-MX"), QStringLiteral("et"),    QStringLiteral("eu"),
            QStringLiteral("fa"),    QStringLiteral("fo"),    QStringLiteral("fr"),    QStringLiteral("fy"),
            QStringLiteral("ga"),    QStringLiteral("gd"),    QStringLiteral("gl"),    QStringLiteral("he"),
            QStringLiteral("hr"),    QStringLiteral("hu"),    QStringLiteral("hy"),    QStringLiteral("is"),
            QStringLiteral("it"),    QStringLiteral("ka"),    QStringLiteral("ko"),    QStringLiteral("la"),
            QStringLiteral("lb"),    QStringLiteral("lt"),    QStringLiteral("lv"),    QStringLiteral("mk"),
            QStringLiteral("mn"),    QStringLiteral("nb"),    QStringLiteral("nl"),    QStringLiteral("nn"),
            QStringLiteral("oc"),    QStringLiteral("pl"),    QStringLiteral("pt"),    QStringLiteral("pt-PT"),
            QStringLiteral("ro"),    QStringLiteral("ru"),    QStringLiteral("sk"),    QStringLiteral("sl"),
            QStringLiteral("sr"),    QStringLiteral("sr-Latn"), QStringLiteral("sv"),  QStringLiteral("sv-FI"),
            QStringLiteral("tr"),    QStringLiteral("uk"),    QStringLiteral("vi")};
}

void SpellDownloads::download(const QString &id)
{
    if (m_jobs.contains(id) || id.isEmpty() || id.contains(QLatin1Char('/')) || id.contains(QLatin1Char('\\'))
        || id.contains(QStringLiteral("..")))
        return;
    const QString folder = SpellDictionaries::folder(m_dataDirectory) + QLatin1Char('/') + id + QStringLiteral(".download");
    QDir(folder).removeRecursively();
    if (!QDir().mkpath(folder)) {
        emit finished(id, false, tr("The folder %1 could not be created.").arg(QDir::toNativeSeparators(folder)));
        return;
    }
    m_jobs.insert(id, {{QStringLiteral("index.aff"), QStringLiteral("index.dic"), QStringLiteral("license")}, folder});
    next(id);
}

void SpellDownloads::next(const QString &id)
{
    Job &job = m_jobs[id];
    if (job.files.isEmpty()) {
        // All there: replace the language's folder.
        const QString target = SpellDictionaries::folder(m_dataDirectory) + QLatin1Char('/') + id;
        QDir(target).removeRecursively();
        const bool moved = QDir().rename(job.folder, target);
        m_jobs.remove(id);
        emit finished(id, moved, moved ? QString() : tr("The dictionary could not be moved to %1.").arg(QDir::toNativeSeparators(target)));
        return;
    }
    if (!m_network)
        m_network = new QNetworkAccessManager(this);
    const QString file = job.files.takeFirst();
    QNetworkRequest request(QUrl(m_source.arg(id) + file));
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
    request.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("w+"));
    QNetworkReply *reply = m_network->get(request);
    connect(reply, &QNetworkReply::finished, this, [this, reply, id, file] {
        reply->deleteLater();
        if (!m_jobs.contains(id))
            return;
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const bool ok = reply->error() == QNetworkReply::NoError && (status == 0 || status == 200);
        if (!ok) {
            if (file == QLatin1String("license")) { // optional
                next(id);
                return;
            }
            fail(id, reply->error() != QNetworkReply::NoError ? reply->errorString() : tr("HTTP status %1").arg(status));
            return;
        }
        QFile out(m_jobs[id].folder + QLatin1Char('/') + file);
        if (!out.open(QIODevice::WriteOnly) || out.write(reply->readAll()) < 0) {
            fail(id, out.errorString());
            return;
        }
        out.close();
        next(id);
    });
}

void SpellDownloads::fail(const QString &id, const QString &error)
{
    QDir(m_jobs[id].folder).removeRecursively();
    m_jobs.remove(id);
    emit finished(id, false, error);
}

bool SpellDownloads::remove(const QString &id)
{
    if (id.isEmpty() || id.contains(QLatin1Char('/')) || id.contains(QLatin1Char('\\')) || id.contains(QStringLiteral("..")))
        return false;
    return QDir(SpellDictionaries::folder(m_dataDirectory) + QLatin1Char('/') + id).removeRecursively();
}

} // namespace wplus

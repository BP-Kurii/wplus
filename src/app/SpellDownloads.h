#pragma once

#include <QHash>
#include <QObject>
#include <QStringList>

class QNetworkAccessManager;
class QNetworkReply;

namespace wplus {

// Downloads Hunspell dictionaries into <data>/dictionaries/<id>. Only when the user
// asks for it; nothing about the user is sent. The files go into "<id>.download" first and
// replace the language's folder only when all arrived, so a failed download leaves no half
// dictionary behind. The source is a URL pattern with %1 for the language (default: the
// UTF-8 Hunspell dictionaries collected at github.com/wooorm/dictionaries); file:// works too.
class SpellDownloads : public QObject
{
    Q_OBJECT

public:
    explicit SpellDownloads(const QString &dataDirectory, QObject *parent = nullptr);
    ~SpellDownloads() override;

    static QString defaultSource();
    // The languages the default source has (ids like "de", "en-GB"), sorted.
    static QStringList catalog();

    void setSource(const QString &pattern) { m_source = pattern; }
    void download(const QString &id);
    bool isDownloading(const QString &id) const { return m_jobs.contains(id); }
    // Deletes an installed dictionary.
    bool remove(const QString &id);

signals:
    void finished(const QString &id, bool ok, const QString &error);

private:
    struct Job
    {
        QStringList files; // still to fetch
        QString folder;    // the temporary folder
    };
    void next(const QString &id);
    void fail(const QString &id, const QString &error);

    QString m_dataDirectory;
    QString m_source;
    QNetworkAccessManager *m_network = nullptr; // made with the first download
    QHash<QString, Job> m_jobs;
};

} // namespace wplus

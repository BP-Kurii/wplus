#include "NetworkPath.h"

#include <QUrl>

namespace wplus {

QString networkHost(const QString &pathOrUrl)
{
    QString path = pathOrUrl.trimmed();
    QString host;
    if (path.startsWith(QLatin1String("file:"), Qt::CaseInsensitive)) {
        host = QUrl(path).host();
    } else {
        path.replace(QLatin1Char('\\'), QLatin1Char('/'));
        bool network = pathOrUrl.trimmed().startsWith(QLatin1String("\\\\"));
#ifdef Q_OS_WIN
        network = network || path.startsWith(QLatin1String("//"));
#endif
        if (!network)
            return {};
        QString rest = path.mid(2);
        if (rest.startsWith(QLatin1String("?/UNC/"), Qt::CaseInsensitive) || rest.startsWith(QLatin1String("./UNC/"), Qt::CaseInsensitive))
            rest = rest.mid(6);
        else if (rest.startsWith(QLatin1String("?/")) || rest.startsWith(QLatin1String("./")))
            return {}; // a device path on this computer (\\?\C:\..., \\.\pipe\...)
        host = rest.section(QLatin1Char('/'), 0, 0);
    }
    host = host.toLower();
    if (host.isEmpty() || host == QLatin1String("localhost") || host == QLatin1String("127.0.0.1") || host == QLatin1String("::1"))
        return {};
    return host;
}

bool mayReadBySelf(const QString &path, const QString &documentPath)
{
    const QString host = networkHost(path);
    return host.isEmpty() || host == networkHost(documentPath);
}

} // namespace wplus

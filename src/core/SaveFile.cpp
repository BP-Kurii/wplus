#include "core/SaveFile.h"

#include <QDir>
#include <QFileInfo>
#include <QSaveFile>
#include <QThread>

namespace wplus {

bool writeFileReplacing(const QString &path, const QByteArray &bytes, QString *error)
{
    QDir().mkpath(QFileInfo(path).absolutePath());
    for (int attempt = 0;; ++attempt) {
        QSaveFile out(path);
        if (!out.open(QIODevice::WriteOnly) || out.write(bytes) != bytes.size()) {
            if (error)
                *error = out.errorString();
            return false;
        }
        if (out.commit())
            return true;
        if (attempt + 1 >= kSaveAttempts) {
            if (error)
                *error = out.errorString();
            return false;
        }
        QThread::msleep(kSaveRetryDelayMs << attempt);
    }
}

} // namespace wplus

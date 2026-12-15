// A stand-in for OpenSSH's sftp in tst_remotefiles: it checks the command line, asks for the
// password through $SSH_ASKPASS like ssh does, and runs the batch's "get"/"put" on the folder
// $FAKE_SFTP_ROOT (the server's file system). $FAKE_SFTP_PASSWORD is the right password;
// $FAKE_SFTP_LOG gets the arguments and the batch.

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QProcess>
#include <QTextStream>

#include <cstdio>
#include <iostream>
#include <string>

namespace {

// The words of a batch line: quoted with "..." and \ escapes, as sftp reads them.
QStringList words(const QString &line)
{
    QStringList out;
    QString word;
    bool quoted = false;
    bool any = false;
    for (qsizetype i = 0; i < line.size(); ++i) {
        const QChar c = line[i];
        if (c == QLatin1Char('\\') && i + 1 < line.size()) {
            word += line[++i];
            any = true;
        } else if (c == QLatin1Char('"')) {
            quoted = !quoted;
            any = true;
        } else if (c.isSpace() && !quoted) {
            if (any)
                out << word;
            word.clear();
            any = false;
        } else {
            word += c;
            any = true;
        }
    }
    if (any)
        out << word;
    return out;
}

} // namespace

int main(int argc, char *argv[])
{
    QCoreApplication app(argc, argv);
    const QStringList arguments = app.arguments().mid(1);
    QString batch;
    std::string line;
    while (std::getline(std::cin, line))
        batch += QString::fromStdString(line) + QLatin1Char('\n');
    if (const QString log = qEnvironmentVariable("FAKE_SFTP_LOG"); !log.isEmpty()) {
        QFile file(log);
        if (file.open(QIODevice::Append)) {
            QTextStream(&file) << arguments.join(QLatin1Char(' ')) << '\n' << batch;
        }
    }
    if (!arguments.contains(QStringLiteral("--")) || !arguments.contains(QStringLiteral("BatchMode=no"))) {
        std::fprintf(stderr, "bad arguments\n");
        return 2;
    }
    // Up to three tries, like ssh.
    bool in = false;
    for (int attempt = 0; attempt < 3 && !in; ++attempt) {
        QProcess askpass;
        askpass.start(qEnvironmentVariable("SSH_ASKPASS"), {arguments.last() + QStringLiteral("'s password: ")});
        if (!askpass.waitForFinished(60000) || askpass.exitCode() != 0) {
            std::fprintf(stderr, "Permission denied (cancelled).\n");
            return 255;
        }
        in = QString::fromUtf8(askpass.readAllStandardOutput()).chopped(1) == qEnvironmentVariable("FAKE_SFTP_PASSWORD");
    }
    if (!in) {
        std::fprintf(stderr, "Permission denied (password).\n");
        return 255;
    }
    const QDir root(qEnvironmentVariable("FAKE_SFTP_ROOT"));
    for (const QString &command : batch.split(QLatin1Char('\n'), Qt::SkipEmptyParts)) {
        const QStringList w = words(command);
        if (w.size() != 3)
            return 3;
        const bool get = w[0] == QLatin1String("get");
        const QString remote = root.filePath((get ? w[1] : w[2]).mid(w[get ? 1 : 2].startsWith(QLatin1Char('/')) ? 1 : 0));
        const QString local = get ? w[2] : w[1];
        const QString from = get ? remote : local;
        const QString to = get ? local : remote;
        if (!get && !QFileInfo(remote).isWritable() && QFileInfo::exists(remote)) {
            std::fprintf(stderr, "remote open(\"%s\"): Permission denied\n", qPrintable(w[2]));
            return 1;
        }
        QFile::remove(to);
        if (!QFile::copy(from, to)) {
            std::fprintf(stderr, "File \"%s\" not found.\n", qPrintable(from));
            return 1;
        }
    }
    return 0;
}

#pragma once

#include <wplus/PluginApi.h>

#include <QDialog>
#include <QPointer>
#include <QObject>
#include <QStringList>

#include <atomic>
#include <functional>
#include <memory>
#include <utility>
#include <vector>

class QCheckBox;
class QLabel;
class QLineEdit;
class QProgressBar;
class QPushButton;
class QRadioButton;
class QTreeWidget;

namespace wplus {

// Checksums of bytes: several algorithms in one pass over the data.
class Checksums
{
public:
    struct Algorithm
    {
        QString id;   // "md5", "sha256", "crc32", ...
        QString name; // "MD5", "SHA-256", ...
    };
    // id and value (lowercase hex; ssdeep "blocksize:hash:hash", TLSH "T1..."; empty when the
    // algorithm has nothing to hash), in the order of algorithms()
    using Results = std::vector<std::pair<QString, QString>>;

    // The supported algorithms, in the order they are shown.
    static const std::vector<Algorithm> &algorithms();
    static QString nameOf(const QString &id);
    // ssdeep, imphash and the Rich header hash read the data again after the pass.
    static bool needsWholeData(const QString &id);
    // Values that must not be shown in uppercase (ssdeep is Base64).
    static bool isCaseSensitive(const QString &id);

    explicit Checksums(const QStringList &ids);
    ~Checksums();
    void add(QByteArrayView bytes);
    Results results() const;

    // Reads `size` bytes in chunks and hashes them with every algorithm at once.
    // Returns nothing if `cancelled` was set; `progress` gets the bytes done so far.
    static Results compute(const QStringList &ids, qint64 size, const std::function<QByteArray(qint64, qint64)> &read,
                           const std::atomic_bool &cancelled, const std::function<void(qint64)> &progress = {});
    // The id of the result equal to `expected` (hex in any case; spaces, colons and a
    // prefix like "sha256:" or "SHA256 (file) = " are ignored), or empty.
    static QString match(const QString &expected, const Results &results);

private:
    struct State;
    std::unique_ptr<State> m_state;
};

// Tools → Checksums: a dialog for the selection, the text of the document or a file.
class ChecksumDialog : public QDialog
{
    Q_OBJECT

public:
    ChecksumDialog(PluginHost &host, QWidget *parent);
    ~ChecksumDialog() override;

    // Fills the comparison field (e.g. from the clipboard) and focuses it.
    void startComparing(const QString &expected);
    void calculate();
    bool isRunning() const { return m_running; }
    Checksums::Results results() const { return m_results; }

signals:
    void finished(); // a calculation ended (also when cancelled)

protected:
    void reject() override;

private:
    void updateSources();
    void showResults();
    void compare();
    void browse();
    void cancel();
    QStringList chosenAlgorithms() const;

    PluginHost &m_host;
    QRadioButton *m_selection;
    QRadioButton *m_text;
    QRadioButton *m_file;
    QLineEdit *m_path;
    QPushButton *m_browse;
    std::vector<std::pair<QString, QCheckBox *>> m_algorithms;
    QCheckBox *m_uppercase;
    QPushButton *m_calculate;
    QPushButton *m_cancel;
    QProgressBar *m_progress;
    QTreeWidget *m_list;
    QPushButton *m_copyAll;
    QLineEdit *m_expected;
    QLabel *m_verdict;
    Checksums::Results m_results;
    bool m_running = false;
    std::shared_ptr<std::atomic_bool> m_cancelled;
};

class ChecksumPlugin : public QObject, public Plugin
{
    Q_OBJECT
    Q_INTERFACES(wplus::Plugin)

public:
    QString id() const override { return QStringLiteral("org.wplus.checksums"); }
    QString name() const override;
    QString description() const override;
    void initialize(PluginHost &host) override;
    void shutdown() override;

    // The open dialog (for tests), or nullptr.
    ChecksumDialog *dialog() const { return m_dialog; }

private:
    void open(bool compare);

    PluginHost *m_host = nullptr;
    QPointer<ChecksumDialog> m_dialog;
};

} // namespace wplus

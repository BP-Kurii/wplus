#pragma once

#include <wplus/PluginApi.h>

#include <QObject>

#include <functional>
#include <optional>

namespace wplus {

// The text tools in Tools: Encode/Decode (Base64, URL, HTML entities, Quoted-Printable,
// JSON and C strings, \uXXXX, text and hex), Show JWT, Generate (UUID, random text, Lorem ipsum,
// date and time) and Convert (Unix time and dates, number systems, case styles). They work on
// the selection; without one, encoders work on the whole document and converters on the word
// at the caret. Each change is one undo step. The functions themselves are in TextTools.h.
// (Its id stays org.wplus.converter: it began as the ASCII/hex converter.)
class ConverterPlugin : public QObject, public Plugin, public ContextMenuProvider
{
    Q_OBJECT
    Q_INTERFACES(wplus::Plugin)

public:
    QString id() const override { return QStringLiteral("org.wplus.converter"); }
    QString name() const override;
    QString description() const override;
    void initialize(PluginHost &host) override;
    void shutdown() override;
    PluginSettingsPage *createSettingsPage(QWidget *parent) override;
    // "Edit Color..." on a color value.
    void entries(const ContextMenuRequest &request, std::vector<ContextMenuEntry> &entries) override;
    void run(const ContextMenuRequest &request, const QString &id) override;
    // Tools > Pick Color: the color at the caret in its notation, or a new one (for tests: `chosen`
    // instead of asking).
    bool pickColor(const std::optional<QColor> &chosen = std::nullopt);
    void *extension(QByteArrayView name) override
    {
        Q_UNUSED(name);
        return nullptr;
    }

    // "A\0" -> "4100"
    static QByteArray toHex(const QByteArray &bytes);
    // "41 00" -> "A\0"; whitespace is ignored. Nullopt if not hexadecimal.
    static std::optional<QByteArray> fromHex(const QByteArray &hex);

    // What a tool works on when nothing is selected.
    enum class Target { Document, Word, Number, Time, Token };
    // Runs `change` on the target's bytes and puts the result in its place; false (with a
    // message) if it cannot. For tests too.
    bool apply(Target target, const std::function<std::optional<QByteArray>(const QByteArray &)> &change,
               const QString &failure);
    bool insert(const QString &text); // at the caret, replacing the selection

private:
    void addEncoder(const QString &text, const QString &id, const std::function<std::optional<QByteArray>(const QByteArray &)> &change,
                    const QString &failure, Target target = Target::Document);
    void showJwt();
    void decodeBytes(); // XOR, ROT, Base64 with an own alphabet
    void textStatistics();
    void randomText();
    void dateTime(bool ask);
    void message(const QString &text);
    void openResult(EditorAccess *editor, const QByteArray &output); // read-only documents: a new tab

    PluginHost *m_host = nullptr;
};

} // namespace wplus

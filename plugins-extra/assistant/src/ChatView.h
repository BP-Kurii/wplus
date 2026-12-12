#pragma once

#include "SecretMask.h"

#include <QTextBrowser>
#include <QUrl>

#include <functional>

namespace assistant {

// The chat: the model's answers as Markdown. An answer can come from text an attacker wrote (a
// web page or file the model read), so the view
// - loads no pictures by itself (only data: ones inside the answer): a picture on another
//   computer (\\server\share, http://) would tell that computer what is in its address, and
//   on Windows hand it the user's sign-in;
// - puts the real values of secrets only into the visible text, never into the address of a
//   link or picture, so an address cannot carry them away;
// - opens http, https and mailto links in the browser and asks first for any other scheme.
class ChatView : public QTextBrowser
{
    Q_OBJECT
public:
    explicit ChatView(QWidget *parent = nullptr);

    // Shows `markdown` (secrets still as placeholders) with the placeholders of `secrets` replaced
    // by their values in the text.
    void showMarkdown(const QString &markdown, const SecretMask &secrets);

    // For tests: what opens a link and what asks about an unusual one.
    void setOpener(std::function<void(const QUrl &)> opener) { m_opener = std::move(opener); }
    void setAsker(std::function<bool(const QUrl &)> asker) { m_asker = std::move(asker); }
    // Opens `url` if its scheme is one of the plain ones or the user agrees.
    void openLink(const QUrl &url);

protected:
    QVariant loadResource(int type, const QUrl &name) override;

private:
    bool ask(const QUrl &url);

    std::function<void(const QUrl &)> m_opener;
    std::function<bool(const QUrl &)> m_asker;
};

} // namespace assistant

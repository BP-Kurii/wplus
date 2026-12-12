#include "ChatView.h"

#include <QDesktopServices>
#include <QImage>
#include <QMessageBox>
#include <QRegularExpression>
#include <QTextCursor>
#include <QTextDocument>

namespace assistant {

ChatView::ChatView(QWidget *parent)
    : QTextBrowser(parent)
{
    setOpenLinks(false); // anchorClicked decides
    setOpenExternalLinks(false);
    connect(this, &QTextBrowser::anchorClicked, this, &ChatView::openLink);
}

void ChatView::showMarkdown(const QString &markdown, const SecretMask &secrets)
{
    setMarkdown(markdown);
    // Placeholders in the text get their values; addresses of links and pictures are formats,
    // not text, so they keep the placeholders.
    static const QRegularExpression placeholder(QStringLiteral("«SECRET_\\d+»"));
    QTextDocument *doc = document();
    QTextCursor at(doc);
    for (;;) {
        at = doc->find(placeholder, at);
        if (at.isNull())
            break;
        const QString value = secrets.unmask(at.selectedText());
        if (value != at.selectedText())
            at.insertText(value); // keeps the character format (bold, code, link text)
    }
}

void ChatView::openLink(const QUrl &url)
{
    static const QStringList kPlain{QStringLiteral("http"), QStringLiteral("https"), QStringLiteral("mailto")};
    if (!kPlain.contains(url.scheme().toLower()) && !ask(url))
        return;
    if (m_opener)
        m_opener(url);
    else
        QDesktopServices::openUrl(url);
}

bool ChatView::ask(const QUrl &url)
{
    if (m_asker)
        return m_asker(url);
    const QString scheme = url.scheme().isEmpty() ? tr("(none)") : url.scheme();
    QMessageBox box(QMessageBox::Question, tr("Open Link"), tr("The link starts the program registered for \"%1:\" links.").arg(scheme),
                    QMessageBox::Open | QMessageBox::Cancel, this);
    box.setTextFormat(Qt::PlainText);
    box.setInformativeText(url.toString().left(500));
    box.setDefaultButton(QMessageBox::Cancel);
    return box.exec() == QMessageBox::Open;
}

QVariant ChatView::loadResource(int type, const QUrl &name)
{
    // Only what the answer carries itself; never a file or another computer.
    // An SVG could name further files itself: only plain pictures.
    static const QRegularExpression plain(QStringLiteral("^data:image/(png|jpeg|gif|bmp|webp);base64,(.*)$"),
                                          QRegularExpression::CaseInsensitiveOption);
    if (type != QTextDocument::ImageResource)
        return {};
    const QRegularExpressionMatch m = plain.match(name.toString(QUrl::FullyEncoded));
    if (!m.hasMatch() || m.capturedLength(2) > 8 * 1024 * 1024)
        return {};
    QImage image;
    if (!image.loadFromData(QByteArray::fromBase64(QByteArray::fromPercentEncoding(m.captured(2).toLatin1())),
                            m.captured(1).toUpper().toLatin1().constData()))
        return {};
    return image;
}

} // namespace assistant

#include "SystemColorScheme.h"

#include <QGuiApplication>

#if defined(WPLUS_HAVE_DBUS)
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusVariant>
#endif

namespace wplus::SystemColorScheme {

#if defined(WPLUS_HAVE_DBUS)
namespace {

const QString kService = QStringLiteral("org.freedesktop.portal.Desktop");
const QString kPath = QStringLiteral("/org/freedesktop/portal/desktop");
const QString kInterface = QStringLiteral("org.freedesktop.portal.Settings");
const QString kNamespace = QStringLiteral("org.freedesktop.appearance");
const QString kKey = QStringLiteral("color-scheme");

bool asked()
{
    return QGuiApplication::platformName() != QLatin1String("offscreen") && QDBusConnection::sessionBus().isConnected();
}

// The portal's value: 0 no preference, 1 prefer dark, 2 prefer light.
Qt::ColorScheme fromPortal(const QVariant &value)
{
    QVariant v = value;
    while (v.canConvert<QDBusVariant>() && v.userType() == qMetaTypeId<QDBusVariant>())
        v = v.value<QDBusVariant>().variant();
    switch (v.toUInt()) {
    case 1: return Qt::ColorScheme::Dark;
    case 2: return Qt::ColorScheme::Light;
    default: return Qt::ColorScheme::Unknown;
    }
}

class Watcher : public QObject
{
    Q_OBJECT
public:
    Watcher(QObject *context, std::function<void()> changed)
        : QObject(context)
        , m_changed(std::move(changed))
    {
    }

public slots:
    void settingChanged(const QString &group, const QString &key, const QDBusVariant &)
    {
        if (group == kNamespace && key == kKey && m_changed)
            m_changed();
    }

private:
    std::function<void()> m_changed;
};

} // namespace

Qt::ColorScheme portalScheme()
{
    if (!asked())
        return Qt::ColorScheme::Unknown;
    QDBusMessage call = QDBusMessage::createMethodCall(kService, kPath, kInterface, QStringLiteral("ReadOne"));
    call << kNamespace << kKey;
    const QDBusMessage reply = QDBusConnection::sessionBus().call(call, QDBus::Block, 300);
    if (reply.type() != QDBusMessage::ReplyMessage || reply.arguments().isEmpty())
        return Qt::ColorScheme::Unknown;
    return fromPortal(reply.arguments().first());
}

void watch(QObject *context, std::function<void()> changed)
{
    if (!asked())
        return;
    auto *watcher = new Watcher(context, std::move(changed));
    QDBusConnection::sessionBus().connect(kService, kPath, kInterface, QStringLiteral("SettingChanged"), watcher,
                                          SLOT(settingChanged(QString, QString, QDBusVariant)));
}

#else

Qt::ColorScheme portalScheme()
{
    return Qt::ColorScheme::Unknown;
}

void watch(QObject *, std::function<void()>)
{
}

#endif

} // namespace wplus::SystemColorScheme

#if defined(WPLUS_HAVE_DBUS)
#include "SystemColorScheme.moc"
#endif

#include "AssistantPlugin.h"

#include "AssistantPanel.h"
#include "AssistantSettingsPage.h"

#include <QAction>
#include <QActionGroup>
#include <QDockWidget>
#include <QMainWindow>
#include <QMenu>
#include <QPainter>
#include <QPainterPath>
#include <QToolButton>

namespace assistant {

namespace {

// A speech bubble with a spark: drawn, so it needs no image file.
QIcon assistantIcon()
{
    QIcon icon;
    for (int size : {16, 24, 32, 48}) {
        QPixmap pixmap(size, size);
        pixmap.fill(Qt::transparent);
        QPainter painter(&pixmap);
        painter.setRenderHint(QPainter::Antialiasing);
        const qreal s = size / 16.0;
        QPainterPath bubble;
        bubble.addRoundedRect(QRectF(1 * s, 1.5 * s, 14 * s, 10 * s), 3 * s, 3 * s);
        QPainterPath tail;
        tail.moveTo(4 * s, 11 * s);
        tail.lineTo(4 * s, 15 * s);
        tail.lineTo(8 * s, 11 * s);
        tail.closeSubpath();
        painter.fillPath(bubble.united(tail), QColor(0x3b, 0x6e, 0xd1));
        QPainterPath spark;
        const QPointF c(8 * s, 6.5 * s);
        const qreal r = 3.6 * s;
        const qreal w = 0.9 * s;
        spark.moveTo(c.x(), c.y() - r);
        spark.quadTo(c.x() + w, c.y() - w, c.x() + r, c.y());
        spark.quadTo(c.x() + w, c.y() + w, c.x(), c.y() + r);
        spark.quadTo(c.x() - w, c.y() + w, c.x() - r, c.y());
        spark.quadTo(c.x() - w, c.y() - w, c.x(), c.y() - r);
        painter.fillPath(spark, Qt::white);
        painter.end();
        icon.addPixmap(pixmap);
    }
    return icon;
}

} // namespace

void AssistantPlugin::initialize(wplus::PluginHost &host)
{
    m_host = &host;
    m_settings = AssistantSettings::load(host);
    m_toggle = host.addToolBarAction(tr("Assistant"), assistantIcon(), QStringLiteral("panel"));
    m_toggle->setCheckable(true);
    m_toggle->setToolTip(tr("Assistant: chat with an AI model about the document"));
    connect(m_toggle, &QAction::triggered, this, &AssistantPlugin::showPanel);
    // Among the other panels in the View menu, in step with the toolbar button.
    m_viewToggle = host.addViewAction({}, tr("Assistant"), QStringLiteral("show"));
    m_viewToggle->setCheckable(true);
    m_viewToggle->setToolTip(m_toggle->toolTip());
    connect(m_viewToggle, &QAction::triggered, this, &AssistantPlugin::showPanel);
    QAction *newChat = host.addMenuAction({tr("Assistant")}, tr("New Chat"), QStringLiteral("newChat"));
    connect(newChat, &QAction::triggered, this, [this] {
        showPanel(true);
        if (m_panel)
            m_panel->newChat();
    });

    // The model, switched from the status bar.
    m_modelButton = new QToolButton;
    m_modelButton->setObjectName(QStringLiteral("assistantModelButton"));
    m_modelButton->setAutoRaise(true);
    m_modelButton->setPopupMode(QToolButton::InstantPopup);
    m_modelButton->setToolTip(tr("The assistant's model: click to switch"));
    auto *menu = new QMenu(m_modelButton);
    m_modelButton->setMenu(menu);
    connect(menu, &QMenu::aboutToShow, this, &AssistantPlugin::fillModelMenu);
    host.addStatusBarWidget(m_modelButton);
    updateModelButton();

    if (host.value(QStringLiteral("panelVisible"), false).toBool())
        showPanel(true);
}

void AssistantPlugin::shutdown()
{
    if (m_dock) {
        m_host->setValue(QStringLiteral("panelVisible"), m_dock->isVisible());
        delete m_dock;
    }
    m_modelButton = nullptr; // the host deletes it
    m_keys.clear();
}

wplus::PluginSettingsPage *AssistantPlugin::createSettingsPage(QWidget *parent)
{
    return new AssistantSettingsPage(*m_host, [this] { reload(); }, parent);
}

void AssistantPlugin::reload()
{
    m_settings = AssistantSettings::load(*m_host);
    m_keys.clear(); // a key may have changed
    if (m_panel)
        m_panel->settingsChanged();
    updateModelButton();
}

std::optional<QString> AssistantPlugin::key(const Provider &provider)
{
    if (const auto it = m_keys.constFind(provider.id); it != m_keys.constEnd())
        return *it;
    std::optional<QString> value = m_host->secret(QStringLiteral("key/") + provider.id);
    if (value)
        m_keys.insert(provider.id, *value);
    return value;
}

void AssistantPlugin::ensurePanel()
{
    if (m_dock)
        return;
    auto *window = qobject_cast<QMainWindow *>(m_host->window());
    m_dock = new QDockWidget(tr("Assistant"), window);
    m_dock->setObjectName(QStringLiteral("assistantDock"));
    m_panel = new AssistantPanel(*m_host, m_settings, [this](const Provider &p) { return key(p); }, m_dock);
    m_dock->setWidget(m_panel);
    connect(m_panel, &AssistantPanel::modelChosen, this, &AssistantPlugin::updateModelButton);
    // Closed with its own button: the toolbar button follows.
    connect(m_dock, &QDockWidget::visibilityChanged, this, [this] {
        if (m_toggle && m_dock)
            m_toggle->setChecked(!m_dock->isHidden());
        if (m_viewToggle && m_dock)
            m_viewToggle->setChecked(!m_dock->isHidden());
    });
    if (window)
        window->addDockWidget(Qt::RightDockWidgetArea, m_dock);
    m_dock->hide();
}

void AssistantPlugin::showPanel(bool show)
{
    if (!show && !m_dock)
        return;
    ensurePanel();
    m_dock->setVisible(show);
    m_toggle->setChecked(show);
    if (m_viewToggle)
        m_viewToggle->setChecked(show);
    m_host->setValue(QStringLiteral("panelVisible"), show);
    if (show) {
        m_dock->raise();
        m_panel->focusQuestion();
    }
}

void AssistantPlugin::fillModelMenu()
{
    QMenu *menu = m_modelButton->menu();
    menu->clear();
    auto *group = new QActionGroup(menu);
    const Provider *current = m_settings.current();
    const QString currentModel = m_settings.currentModel();
    for (const Provider &provider : m_settings.providers) {
        if (!provider.enabled || provider.models.isEmpty())
            continue;
        menu->addSection(provider.name);
        for (const QString &model : provider.models) {
            QAction *action = menu->addAction(model);
            action->setCheckable(true);
            action->setChecked(current && current->id == provider.id && model == currentModel);
            group->addAction(action);
            const QString id = provider.id;
            connect(action, &QAction::triggered, this, [this, id, model] {
                m_settings.provider = id;
                m_settings.model = model;
                m_settings.save(*m_host);
                if (m_panel)
                    m_panel->settingsChanged();
                updateModelButton();
            });
        }
    }
    if (menu->isEmpty())
        menu->addAction(tr("No model: Preferences > Plugins > Assistant"))->setEnabled(false);
    menu->addSeparator();
    connect(menu->addAction(tr("Show Assistant")), &QAction::triggered, this, [this] { showPanel(true); });
}

void AssistantPlugin::updateModelButton()
{
    if (!m_modelButton)
        return;
    const Provider *provider = m_settings.current();
    m_modelButton->setVisible(provider != nullptr);
    if (provider)
        m_modelButton->setText(m_settings.currentModel());
}

} // namespace assistant

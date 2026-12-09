#include "FormatToolBar.h"

#include "FormatCommandDialog.h"
#include "ThemedIcons.h"

#include "core/Document.h"
#include "editor/DocumentStructure.h"
#include "editor/EditorView.h"

#include <QAction>
#include <QDir>
#include <QEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QMenu>
#include <QToolButton>
#include <QPainter>
#include <QPainterPath>

namespace wplus {

FormatToolBar::FormatToolBar(QMenu *menu, QWidget *parent)
    : QToolBar(tr("Format"), parent)
    , m_menu(menu)
{
    setObjectName(QStringLiteral("formatToolBar"));
    setMovable(false);
    m_refreshTimer.setSingleShot(true);
    m_refreshTimer.setInterval(30); // typing moves the caret and changes the text: one update
    connect(&m_refreshTimer, &QTimer::timeout, this, &FormatToolBar::refreshStates);
    m_menu->menuAction()->setVisible(false);
    hide();
}

void FormatToolBar::setView(EditorView *view)
{
    for (const QMetaObject::Connection &connection : m_connections)
        disconnect(connection);
    m_connections.clear();
    m_view = view;
    FormatPlugin *format = view ? view->format() : nullptr;
    if (format != m_format || !m_built) {
        m_format = format;
        rebuild();
    }
    if (view) {
        m_connections.push_back(connect(view, &EditorView::caretPositionChanged, this, &FormatToolBar::scheduleRefresh));
        m_connections.push_back(
            connect(view->document(), &Document::contentsChanged, this, &FormatToolBar::scheduleRefresh));
        m_connections.push_back(
            connect(view->document(), &Document::writeProtectionChanged, this, &FormatToolBar::refreshStates));
    }
    refreshStates();
}

void FormatToolBar::reload()
{
    m_built = false;
    setView(m_view.data());
}

void FormatToolBar::setAllowed(bool allowed)
{
    m_allowed = allowed;
    setVisible(m_allowed && !m_actions.empty());
}

QAction *FormatToolBar::commandAction(const QString &id) const
{
    for (const auto &[commandId, action] : m_actions) {
        if (commandId == id)
            return action;
    }
    return nullptr;
}

void FormatToolBar::rebuild()
{
    m_built = true;
    for (const auto &[id, action] : m_actions)
        delete action;
    m_actions.clear();
    for (const auto &[id, menu] : m_dropDowns)
        delete menu;
    m_dropDowns.clear();
    clear();
    m_menu->clear();
    const std::vector<FormatCommand> commands = m_format ? m_format->commands() : std::vector<FormatCommand>();
    // Drop-downs next to commands (1.23): a copy, the format rebuilds its list on each call.
    std::vector<FormatCommandVariant> variants;
    if (m_format) {
        if (const auto *list = static_cast<const std::vector<FormatCommandVariant> *>(
                m_format->extension(kFormatCommandVariantsExtension)))
            variants = *list;
        if (const auto *forms = static_cast<const std::vector<FormatCommandForm> *>(
                m_format->extension(kFormatCommandFormsExtension)))
            m_forms = *forms;
        else
            m_forms.clear();
    } else {
        m_forms.clear();
    }
    const QColor color = palette().color(QPalette::WindowText);
    for (const FormatCommand &command : commands) {
        auto *action = new QAction(command.text, this);
        action->setObjectName(QStringLiteral("format:") + command.id);
        action->setCheckable(command.checkable);
        action->setIcon(!command.icon.isEmpty() && QIcon::hasThemeIcon(command.icon) ? themedIcon(command.icon, palette())
                                                                                       : symbolIcon(command.symbol, color));
        if (!command.shortcut.isEmpty()) {
            action->setShortcut(QKeySequence::fromString(command.shortcut, QKeySequence::PortableText));
            action->setToolTip(QStringLiteral("%1 (%2)").arg(command.text,
                                                            action->shortcut().toString(QKeySequence::NativeText)));
        }
        connect(action, &QAction::triggered, this, [this, id = command.id] {
            if (m_view) {
                m_view->applyFormatCommand(id);
                m_view->setFocus();
            }
            refreshStates();
        });
        if (command.separatorBefore && !m_actions.empty()) {
            addSeparator();
            m_menu->addSeparator();
        }
        addAction(action);
        m_menu->addAction(action);
        m_actions.emplace_back(command.id, action);

        QMenu *dropDown = nullptr;
        for (const FormatCommandVariant &variant : variants) {
            if (variant.command != command.id)
                continue;
            if (!dropDown) {
                dropDown = new QMenu(command.text, this);
                dropDown->setObjectName(QStringLiteral("formatDropDown:") + command.id);
            }
            if (variant.separatorBefore)
                dropDown->addSeparator();
            QAction *item = dropDown->addAction(variant.text);
            item->setObjectName(QStringLiteral("format:") + variant.id);
            connect(item, &QAction::triggered, this, [this, variant] { applyVariant(variant); });
        }
        if (dropDown) {
            if (auto *button = qobject_cast<QToolButton *>(widgetForAction(action))) {
                button->setMenu(dropDown);
                button->setPopupMode(QToolButton::MenuButtonPopup);
            }
            m_menu->addMenu(dropDown); // also in the Format menu, as a sub-menu
            m_dropDowns.emplace_back(command.id, dropDown);
        }
    }
    m_shownHostActions.clear();
    if (m_format && m_hostApplies)
        for (QAction *action : std::as_const(m_hostActions))
            if (m_hostApplies(m_format, action))
                m_shownHostActions << action;
    m_hostShown = !m_shownHostActions.isEmpty();
    if (m_hostShown) {
        if (!m_actions.empty()) {
            addSeparator();
            m_menu->addSeparator();
        }
        for (QAction *action : std::as_const(m_shownHostActions)) {
            action->setIcon(symbolIcon(action->property("wplusSymbol").toString(), color));
            addAction(action);
            m_menu->addAction(action);
        }
    }
    const bool any = !m_actions.empty() || m_hostShown;
    m_menu->menuAction()->setVisible(any);
    setVisible(m_allowed && any);
}

void FormatToolBar::setHostActions(const QList<QAction *> &actions, std::function<bool(const FormatPlugin *, const QAction *)> applies)
{
    m_hostActions = actions;
    m_hostApplies = std::move(applies);
    if (m_built)
        rebuild();
}

void FormatToolBar::scheduleRefresh()
{
    m_refreshTimer.start();
}

void FormatToolBar::refreshStates()
{
    m_refreshTimer.stop();
    if (m_actions.empty() && !m_hostShown)
        return;
    const bool editable = m_view && !m_view->document()->isReadOnly();
    if (m_hostShown) {
        for (QAction *action : std::as_const(m_shownHostActions))
            action->setEnabled(editable || !action->property("wplusEdits").toBool());
    }
    if (m_actions.empty())
        return;
    const QStringList active = m_view ? m_view->activeFormatCommands() : QStringList();
    for (const auto &[id, action] : m_actions) {
        action->setEnabled(editable);
        if (action->isCheckable())
            action->setChecked(active.contains(id));
    }
}

void FormatToolBar::changeEvent(QEvent *event)
{
    QToolBar::changeEvent(event);
    if (event->type() == QEvent::PaletteChange && m_built) {
        rebuild();
        refreshStates();
    }
}

namespace {

FormatToolBar::FileChooser &fileChooser()
{
    static FormatToolBar::FileChooser chooser = [](QWidget *parent, const QString &title, const QString &folder,
                                                    const QString &filter) {
        return QFileDialog::getOpenFileName(parent, title, folder, filter);
    };
    return chooser;
}

FormatToolBar::FormAsker &formAsker()
{
    static FormatToolBar::FormAsker asker = [](QWidget *parent, const FormatCommandForm &form,
                                               const std::function<std::optional<QString>(const QString &)> &preview) {
        FormatCommandDialog dialog(form, preview, parent);
        return dialog.exec() == QDialog::Accepted ? dialog.commandId() : QString();
    };
    return asker;
}

} // namespace

void FormatToolBar::setFormAsker(FormAsker asker)
{
    static const FormAsker standard = formAsker();
    formAsker() = asker ? std::move(asker) : standard;
}

void FormatToolBar::setFileChooser(FileChooser chooser)
{
    fileChooser() = chooser ? std::move(chooser) : [](QWidget *parent, const QString &title, const QString &folder,
                                                      const QString &filter) {
        return QFileDialog::getOpenFileName(parent, title, folder, filter);
    };
}

QMenu *FormatToolBar::dropDown(const QString &id) const
{
    for (const auto &[command, menu] : m_dropDowns) {
        if (command == id)
            return menu;
    }
    return nullptr;
}

void FormatToolBar::applyVariant(const FormatCommandVariant &variant)
{
    if (!m_view)
        return;
    QString id = variant.id;
    for (const FormatCommandForm &form : m_forms) {
        if (form.variant != variant.id)
            continue;
        QPointer<EditorView> view = m_view;
        id = formAsker()(window(), form, [view](const QString &full) -> std::optional<QString> {
            return view ? view->previewFormatCommand(full) : std::nullopt;
        });
        if (id.isEmpty() || !m_view)
            return;
        break;
    }
    if (!variant.fileFilter.isEmpty()) {
        const QString document = m_view->document()->filePath();
        const QString folder = document.isEmpty() ? QString() : QFileInfo(document).absolutePath();
        const QString file = fileChooser()(window(), variant.text, folder, variant.fileFilter);
        if (file.isEmpty())
            return;
        // Relative to the document, so the folder can be moved with its images.
        const QString path = folder.isEmpty() ? file : QDir(folder).relativeFilePath(file);
        id += QLatin1Char('\n') + QDir::fromNativeSeparators(path);
    }
    m_view->applyFormatCommand(id);
    m_view->setFocus();
    refreshStates();
}

QIcon FormatToolBar::symbolIcon(const QString &symbol, const QColor &color)
{
    QIcon icon;
    for (const int size : {16, 24, 32}) {
        QPixmap pixmap(size, size);
        pixmap.fill(Qt::transparent);
        QPainter painter(&pixmap);
        painter.setRenderHint(QPainter::Antialiasing);
        const qreal unit = size / 16.0;
        const qreal line = std::max<qreal>(1, 1.4 * unit);
        painter.setPen(QPen(color, line, Qt::SolidLine, Qt::RoundCap));
        const auto lines = [&](qreal left, const std::vector<qreal> &ys) {
            for (const qreal y : ys)
                painter.drawLine(QPointF(left * unit, y * unit), QPointF(14.5 * unit, y * unit));
        };
        if (symbol == QLatin1String("list")) {
            painter.setBrush(color);
            for (const qreal y : {4.0, 8.0, 12.0})
                painter.drawEllipse(QPointF(2.5 * unit, y * unit), 1.2 * unit, 1.2 * unit);
            lines(6, {4, 8, 12});
        } else if (symbol == QLatin1String("numbered")) {
            QFont font;
            font.setPixelSize(int(6 * unit));
            font.setBold(true);
            painter.setFont(font);
            painter.drawText(QRectF(0, 1 * unit, 5 * unit, 6 * unit), Qt::AlignCenter, QStringLiteral("1"));
            painter.drawText(QRectF(0, 9 * unit, 5 * unit, 6 * unit), Qt::AlignCenter, QStringLiteral("2"));
            lines(6.5, {4, 12});
        } else if (symbol == QLatin1String("task")) {
            painter.setBrush(Qt::NoBrush);
            painter.drawRoundedRect(QRectF(1 * unit, 3.5 * unit, 9 * unit, 9 * unit), 1.5 * unit, 1.5 * unit);
            QPainterPath check;
            check.moveTo(3 * unit, 8 * unit);
            check.lineTo(5 * unit, 10.5 * unit);
            check.lineTo(9 * unit, 5 * unit);
            painter.drawPath(check);
            lines(12, {8});
        } else if (symbol == QLatin1String("quote")) {
            painter.fillRect(QRectF(1.5 * unit, 2.5 * unit, 2.2 * unit, 11 * unit), color);
            lines(6, {4.5, 8, 11.5});
        } else if (symbol == QLatin1String("code")) {
            QPainterPath code;
            code.moveTo(5 * unit, 4 * unit);
            code.lineTo(1.5 * unit, 8 * unit);
            code.lineTo(5 * unit, 12 * unit);
            code.moveTo(11 * unit, 4 * unit);
            code.lineTo(14.5 * unit, 8 * unit);
            code.lineTo(11 * unit, 12 * unit);
            code.moveTo(9.2 * unit, 3 * unit);
            code.lineTo(6.8 * unit, 13 * unit);
            painter.drawPath(code);
        } else if (symbol == QLatin1String("codeblock")) { // a box with </> inside
            painter.setBrush(Qt::NoBrush);
            painter.drawRoundedRect(QRectF(1 * unit, 2 * unit, 14 * unit, 12 * unit), 1.5 * unit, 1.5 * unit);
            QPainterPath code;
            code.moveTo(6 * unit, 5.5 * unit);
            code.lineTo(3.5 * unit, 8 * unit);
            code.lineTo(6 * unit, 10.5 * unit);
            code.moveTo(10 * unit, 5.5 * unit);
            code.lineTo(12.5 * unit, 8 * unit);
            code.lineTo(10 * unit, 10.5 * unit);
            painter.drawPath(code);
        } else if (symbol == QLatin1String("image")) { // a frame with a mountain and a sun
            painter.setBrush(Qt::NoBrush);
            painter.drawRoundedRect(QRectF(1 * unit, 2.5 * unit, 14 * unit, 11 * unit), 1.5 * unit, 1.5 * unit);
            QPainterPath mountain;
            mountain.moveTo(2.5 * unit, 12 * unit);
            mountain.lineTo(6.5 * unit, 7 * unit);
            mountain.lineTo(9.5 * unit, 10 * unit);
            mountain.lineTo(11 * unit, 8.5 * unit);
            mountain.lineTo(13.5 * unit, 12 * unit);
            painter.drawPath(mountain);
            painter.setBrush(color);
            painter.drawEllipse(QPointF(11.5 * unit, 5.5 * unit), 1.2 * unit, 1.2 * unit);
        } else if (symbol == QLatin1String("table")) { // a grid with a filled header row
            const QRectF frame(1 * unit, 2.5 * unit, 14 * unit, 11 * unit);
            QColor header = color;
            header.setAlphaF(0.35f);
            painter.fillRect(QRectF(frame.left(), frame.top(), frame.width(), 3.5 * unit), header);
            painter.setBrush(Qt::NoBrush);
            painter.drawRect(frame);
            for (const qreal y : {6.0, 9.75})
                painter.drawLine(QPointF(frame.left(), y * unit), QPointF(frame.right(), y * unit));
            for (const qreal x : {5.67, 10.33})
                painter.drawLine(QPointF(x * unit, frame.top()), QPointF(x * unit, frame.bottom()));
        } else if (symbol == QLatin1String("spelling")) { // "abc" with a red wavy line
            QFont font;
            font.setBold(true);
            font.setPixelSize(int(7.5 * unit));
            painter.setFont(font);
            painter.drawText(QRectF(0, 0, size, 10 * unit), Qt::AlignCenter, QStringLiteral("abc"));
            QPainterPath wave;
            wave.moveTo(1.5 * unit, 13 * unit);
            bool up = true;
            for (qreal x = 3 * unit; x <= 14.6 * unit; x += 1.5 * unit, up = !up)
                wave.lineTo(x, (up ? 11.5 : 13) * unit);
            painter.setPen(QPen(QColor::fromRgb(0xE51400), std::max<qreal>(1, 1.2 * unit), Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            painter.setBrush(Qt::NoBrush);
            painter.drawPath(wave);
        } else if (symbol == QLatin1String("spellingIssues")) { // a list, each row with a red wavy mark
            painter.drawLine(QPointF(7 * unit, 4 * unit), QPointF(14.5 * unit, 4 * unit));
            painter.drawLine(QPointF(7 * unit, 8 * unit), QPointF(14.5 * unit, 8 * unit));
            painter.drawLine(QPointF(7 * unit, 12 * unit), QPointF(14.5 * unit, 12 * unit));
            painter.setPen(QPen(QColor::fromRgb(0xE51400), std::max<qreal>(1, 1.1 * unit), Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            painter.setBrush(Qt::NoBrush);
            for (const qreal y : {4.0, 8.0, 12.0}) {
                QPainterPath wave;
                wave.moveTo(1 * unit, (y + 0.8) * unit);
                bool up = true;
                for (qreal x = 2.2 * unit; x <= 5.2 * unit; x += 1.2 * unit, up = !up)
                    wave.lineTo(x, (y + (up ? -0.8 : 0.8)) * unit);
                painter.drawPath(wave);
            }
        } else if (symbol == QLatin1String("syntaxIssues")) { // a red circle with "!"
            painter.setPen(Qt::NoPen);
            painter.setBrush(QColor::fromRgb(0xE51400));
            painter.drawEllipse(QRectF(1 * unit, 1 * unit, 14 * unit, 14 * unit));
            painter.setPen(QPen(Qt::white, std::max<qreal>(1, 2 * unit), Qt::SolidLine, Qt::RoundCap));
            painter.drawLine(QPointF(8 * unit, 4 * unit), QPointF(8 * unit, 9 * unit));
            painter.drawPoint(QPointF(8 * unit, 12 * unit));
        } else if (symbol == QLatin1String("link")) {
            painter.setBrush(Qt::NoBrush);
            painter.save();
            painter.translate(8 * unit, 8 * unit);
            painter.rotate(-45);
            painter.drawRoundedRect(QRectF(-7 * unit, -2.5 * unit, 8 * unit, 5 * unit), 2.5 * unit, 2.5 * unit);
            painter.drawRoundedRect(QRectF(-1 * unit, -2.5 * unit, 8 * unit, 5 * unit), 2.5 * unit, 2.5 * unit);
            painter.restore();
        } else {
            QFont font;
            font.setBold(true);
            font.setPixelSize(int((symbol.size() > 1 ? 10.5 : 12) * unit));
            painter.setFont(font);
            painter.drawText(QRectF(0, 0, size, size), Qt::AlignCenter, symbol);
        }
        painter.end();
        icon.addPixmap(pixmap);
    }
    return icon;
}

} // namespace wplus

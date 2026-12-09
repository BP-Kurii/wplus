#include "ApiRunPanel.h"

#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLocale>
#include <QPushButton>
#include <QTreeWidget>
#include <QVBoxLayout>

namespace wplus {

namespace {

enum Column { NameColumn, StatusColumn, TimeColumn, SizeColumn, DetailsColumn };
constexpr int kIndexRole = Qt::UserRole;

} // namespace

ApiRunPanel::ApiRunPanel(QWidget *parent)
    : QDockWidget(tr("API Run"), parent)
    , m_summary(new QLabel(this))
    , m_stop(new QPushButton(tr("&Stop"), this))
    , m_again(new QPushButton(tr("Run &Again"), this))
    , m_list(new QTreeWidget(this))
{
    setObjectName(QStringLiteral("apiRunPanel"));
    m_stop->setObjectName(QStringLiteral("apiRunStop"));
    m_again->setObjectName(QStringLiteral("apiRunAgain"));
    m_list->setObjectName(QStringLiteral("apiRunList"));
    m_list->setRootIsDecorated(false);
    m_list->setUniformRowHeights(true);
    m_list->setHeaderLabels({tr("Request"), tr("Status"), tr("Time"), tr("Size"), tr("Details")});
    m_list->header()->setStretchLastSection(true);
    m_list->setToolTip(tr("Double-click a request to open its call."));
    auto *top = new QHBoxLayout;
    top->setContentsMargins(4, 2, 4, 2);
    top->addWidget(m_summary, 1);
    top->addWidget(m_stop);
    top->addWidget(m_again);
    auto *body = new QWidget(this);
    auto *layout = new QVBoxLayout(body);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(2);
    layout->addLayout(top);
    layout->addWidget(m_list, 1);
    setWidget(body);
    connect(m_stop, &QPushButton::clicked, this, &ApiRunPanel::stopRequested);
    connect(m_again, &QPushButton::clicked, this, &ApiRunPanel::runAgainRequested);
    connect(m_list, &QTreeWidget::itemActivated, this, [this](QTreeWidgetItem *item) {
        const int index = item->data(NameColumn, kIndexRole).toInt();
        if (index >= 0 && index < int(m_calls.size()) && m_calls[size_t(index)])
            emit openRequested(*m_calls[size_t(index)]);
    });
    m_again->setEnabled(false);
    m_stop->setEnabled(false);
}

void ApiRunPanel::start(const QString &groupName, const QStringList &requestNames)
{
    m_group = groupName;
    m_list->clear();
    m_calls.assign(size_t(requestNames.size()), std::nullopt);
    m_ok = m_failed = m_skipped = 0;
    m_total = int(requestNames.size());
    m_elapsedMs = 0;
    for (int i = 0; i < requestNames.size(); ++i) {
        auto *item = new QTreeWidgetItem(m_list, {requestNames[i], tr("waiting")});
        item->setData(NameColumn, kIndexRole, i);
        item->setForeground(StatusColumn, palette().placeholderText());
    }
    m_stop->setEnabled(true);
    m_again->setEnabled(false);
    updateSummary(true);
}

void ApiRunPanel::addResult(int index, bool ok, bool skipped, const QString &text, const std::optional<ApiCall> &call)
{
    if (index < 0 || index >= m_list->topLevelItemCount())
        return;
    QTreeWidgetItem *item = m_list->topLevelItem(index);
    m_calls[size_t(index)] = call;
    (skipped ? m_skipped : ok ? m_ok : m_failed) += 1;
    const QLocale locale;
    QString status = skipped ? tr("skipped") : ok ? tr("OK") : tr("failed");
    if (call) {
        if (call->status > 0)
            status = QStringLiteral("%1 %2").arg(call->status).arg(QString::fromUtf8(call->reason)).trimmed();
        item->setText(TimeColumn, tr("%1 ms").arg(locale.toString(call->elapsedMs)));
        item->setText(SizeColumn, locale.formattedDataSize(call->size, 1, QLocale::DataSizeTraditionalFormat));
        m_elapsedMs += call->elapsedMs;
        item->setToolTip(NameColumn, QStringLiteral("%1 %2").arg(call->method, call->url));
    }
    item->setText(StatusColumn, status);
    item->setText(DetailsColumn, text);
    item->setToolTip(DetailsColumn, text);
    const QColor color = skipped ? palette().placeholderText().color() : ok ? QColor(0x2E, 0x9E, 0x44) : QColor(0xD0, 0x3A, 0x3A);
    item->setForeground(StatusColumn, color);
    m_list->scrollToItem(item);
    for (int c = 0; c < DetailsColumn; ++c)
        m_list->resizeColumnToContents(c);
    updateSummary(true);
}

void ApiRunPanel::finish(bool stopped)
{
    m_stop->setEnabled(false);
    m_again->setEnabled(true);
    if (stopped)
        for (int i = 0; i < m_list->topLevelItemCount(); ++i)
            if (m_list->topLevelItem(i)->text(StatusColumn) == tr("waiting"))
                m_list->topLevelItem(i)->setText(StatusColumn, tr("not run"));
    updateSummary(false);
}

int ApiRunPanel::rowCount() const
{
    return m_list->topLevelItemCount();
}

QString ApiRunPanel::summary() const
{
    return m_summary->text();
}

void ApiRunPanel::updateSummary(bool running)
{
    QString text = tr("%1: %2 of %n request(s) run", nullptr, m_total).arg(m_group).arg(m_ok + m_failed + m_skipped);
    text += QStringLiteral(" · ") + tr("%n OK", nullptr, m_ok);
    if (m_failed > 0)
        text += QStringLiteral(" · ") + tr("%n failed", nullptr, m_failed);
    if (m_skipped > 0)
        text += QStringLiteral(" · ") + tr("%n skipped", nullptr, m_skipped);
    text += QStringLiteral(" · ") + tr("%1 ms").arg(QLocale().toString(m_elapsedMs));
    if (running)
        text += QStringLiteral(" …");
    m_summary->setText(text);
}

} // namespace wplus

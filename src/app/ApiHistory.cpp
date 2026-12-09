#include "ApiHistory.h"

#include <QDialogButtonBox>
#include <QDir>
#include <QHeaderView>
#include <QLabel>
#include <QLocale>
#include <QPushButton>
#include <QTreeWidget>
#include <QVBoxLayout>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSaveFile>

namespace wplus {

ApiHistory::ApiHistory(QString folder)
    : m_folder(std::move(folder))
{
}

QString ApiHistory::fileOf(const QString &apiId) const
{
    // Ids are UUIDs; anything else is made safe for a file name.
    QString name = apiId;
    static const QRegularExpression unsafe(QStringLiteral("[^A-Za-z0-9._-]"));
    name.replace(unsafe, QStringLiteral("_"));
    return m_folder + QLatin1Char('/') + name + QStringLiteral(".json");
}

std::vector<ApiCall> ApiHistory::calls(const QString &apiId) const
{
    QFile file(fileOf(apiId));
    std::vector<ApiCall> list;
    if (!file.open(QIODevice::ReadOnly))
        return list;
    for (const QJsonValue &item : QJsonDocument::fromJson(file.readAll()).object().value(QStringLiteral("calls")).toArray())
        list.push_back(ApiCall::fromJson(item.toObject()));
    return list;
}

void ApiHistory::add(const ApiCall &call)
{
    if (call.apiId.isEmpty())
        return;
    QJsonArray calls{call.toJson(kMaxBodyBytes)};
    QFile old(fileOf(call.apiId));
    if (old.open(QIODevice::ReadOnly)) {
        for (const QJsonValue &item : QJsonDocument::fromJson(old.readAll()).object().value(QStringLiteral("calls")).toArray())
            if (calls.size() < kMaxCalls)
                calls.append(item);
        old.close();
    }
    const QJsonObject root{{QStringLiteral("format"), QStringLiteral("wplus-api-history")},
                           {QStringLiteral("version"), 1},
                           {QStringLiteral("calls"), calls}};
    QDir().mkpath(m_folder);
    QSaveFile file(fileOf(call.apiId));
    if (!file.open(QIODevice::WriteOnly) || file.write(QJsonDocument(root).toJson(QJsonDocument::Compact)) < 0 || !file.commit())
        qWarning("w+: the API history could not be written: %s", qPrintable(file.errorString()));
}

void ApiHistory::clear(const QString &apiId)
{
    QFile::remove(fileOf(apiId));
}

ApiHistoryDialog::ApiHistoryDialog(const QString &apiName, std::vector<ApiCall> calls, QWidget *parent)
    : QDialog(parent)
    , m_calls(std::move(calls))
    , m_list(new QTreeWidget(this))
{
    setObjectName(QStringLiteral("apiHistoryDialog"));
    setWindowTitle(tr("History: %1").arg(apiName));
    m_list->setObjectName(QStringLiteral("apiHistoryList"));
    m_list->setRootIsDecorated(false);
    m_list->setHeaderLabels({tr("Time"), tr("Status"), tr("Parameters"), tr("Duration"), tr("Environment")});
    m_list->header()->setStretchLastSection(false);
    m_list->header()->setSectionResizeMode(2, QHeaderView::Stretch);
    for (int i = 0; i < int(m_calls.size()); ++i) {
        const ApiCall &call = m_calls[size_t(i)];
        auto *item = new QTreeWidgetItem(m_list);
        item->setText(0, QLocale().toString(call.time, QLocale::ShortFormat));
        item->setText(1, QStringLiteral("%1 %2").arg(call.status).arg(QString::fromUtf8(call.reason)).trimmed());
        item->setText(2, call.summary);
        item->setText(3, tr("%1 ms").arg(QLocale().toString(call.elapsedMs)));
        item->setText(4, call.environment);
        item->setData(0, Qt::UserRole, i);
        if (call.status >= 400)
            item->setForeground(1, QColor(0xC6, 0x28, 0x28));
    }
    if (m_list->topLevelItemCount() > 0)
        m_list->setCurrentItem(m_list->topLevelItem(0));
    auto *note = new QLabel(m_calls.empty() ? tr("No calls of this API were kept yet.")
                                            : tr("The last %n call(s); secrets show as placeholders.", nullptr, int(m_calls.size())),
                            this);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close, this);
    QPushButton *open = buttons->addButton(tr("&Open"), QDialogButtonBox::ActionRole);
    open->setObjectName(QStringLiteral("historyOpen"));
    QPushButton *compare = buttons->addButton(tr("&Compare with Current"), QDialogButtonBox::ActionRole);
    compare->setObjectName(QStringLiteral("historyCompare"));
    open->setEnabled(!m_calls.empty());
    compare->setEnabled(!m_calls.empty());
    connect(open, &QPushButton::clicked, this, [this] {
        if (const ApiCall *call = selected())
            emit openRequested(*call);
    });
    connect(compare, &QPushButton::clicked, this, [this] {
        if (const ApiCall *call = selected()) {
            emit compareRequested(*call);
            accept();
        }
    });
    connect(m_list, &QTreeWidget::itemDoubleClicked, this, [this] {
        if (const ApiCall *call = selected())
            emit openRequested(*call);
    });
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    auto *layout = new QVBoxLayout(this);
    layout->addWidget(m_list, 1);
    layout->addWidget(note);
    layout->addWidget(buttons);
    resize(720, 380);
}

const ApiCall *ApiHistoryDialog::selected() const
{
    const QTreeWidgetItem *item = m_list->currentItem();
    return item ? &m_calls[size_t(item->data(0, Qt::UserRole).toInt())] : nullptr;
}

} // namespace wplus

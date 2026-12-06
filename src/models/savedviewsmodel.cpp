#include "models/savedviewsmodel.h"

#include "services/knowledgeservice.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <QVariantList>

SavedViewsModel::SavedViewsModel(KnowledgeService *service, QObject *parent)
    : QAbstractListModel(parent)
    , m_service(service)
{
    if (!m_service) return;
    connect(m_service, &KnowledgeService::savedViewsReady, this,
            &SavedViewsModel::handleSavedViewsReady);
    connect(m_service, &KnowledgeService::operationFinished, this,
            &SavedViewsModel::handleOperationFinished);
    connect(m_service, &KnowledgeService::savedViewsChanged, this,
            &SavedViewsModel::handleSavedViewsChanged);
    connect(m_service, &KnowledgeService::databaseReadyChanged, this, [this] {
        if (m_service->ready()) reload();
    });
    if (m_service->ready()) reload();
}

int SavedViewsModel::rowCount(const QModelIndex &parent) const
{
    if (parent.isValid()) return 0;
    return m_rows.size();
}

QVariant SavedViewsModel::data(const QModelIndex &index, int role) const
{
    if (!index.isValid() || index.row() < 0 || index.row() >= m_rows.size())
        return {};

    const QVariantMap &row = m_rows.at(index.row());
    switch (role) {
    case Qt::DisplayRole:
        return row.value(QStringLiteral("name"));
    case ViewIdRole:
        return row.value(QStringLiteral("view_id"));
    case NameRole:
        return row.value(QStringLiteral("name"));
    case ViewTypeRole:
        return row.value(QStringLiteral("view_type"));
    case ScopeRole: {
        const QVariantMap presentation = row.value(QStringLiteral("presentation")).toMap();
        return presentation.value(QStringLiteral("scope"), QStringLiteral("all"));
    }
    case QueryRole:
        return row.value(QStringLiteral("query"));
    case PresentationRole:
        return row.value(QStringLiteral("presentation"));
    case SortOrderRole:
        return row.value(QStringLiteral("sort_order"));
    default:
        return {};
    }
}

QHash<int, QByteArray> SavedViewsModel::roleNames() const
{
    return {
        {ViewIdRole, "viewId"},
        {NameRole, "name"},
        {ViewTypeRole, "viewType"},
        {ScopeRole, "scope"},
        {QueryRole, "query"},
        {PresentationRole, "presentation"},
        {SortOrderRole, "sortOrder"},
    };
}

void SavedViewsModel::setActiveViewId(const QString &viewId)
{
    if (m_activeViewId == viewId) return;
    m_activeViewId = viewId;
    emit activeViewIdChanged();
}

void SavedViewsModel::setModified(bool modified)
{
    if (m_modified == modified) return;
    m_modified = modified;
    emit modifiedChanged();
}

void SavedViewsModel::reload()
{
    if (!m_service) {
        setError(QStringLiteral("knowledge service is unavailable"));
        return;
    }
    setError(QString());
    m_pendingRequestId = m_service->requestSavedViews();
    setLoading(m_pendingRequestId > 0);
}

int SavedViewsModel::saveView(const QVariantMap &view, bool clearModifiedOnSuccess)
{
    if (!m_service) {
        setError(QStringLiteral("knowledge service is unavailable"));
        return -1;
    }
    QVariantMap outgoing = view;
    if (outgoing.contains(QStringLiteral("scope"))) {
        QVariantMap presentation = presentationFromView(outgoing);
        presentation.insert(QStringLiteral("scope"), outgoing.value(QStringLiteral("scope")));
        outgoing.insert(QStringLiteral("presentation"), presentation);
        outgoing.remove(QStringLiteral("presentation_json"));
    }
    const int requestId = m_service->saveView(outgoing);
    if (requestId > 0)
        m_pendingOperations.insert(requestId, PendingOperation{clearModifiedOnSuccess, {}});
    else setError(QStringLiteral("the saved view could not be queued"));
    return requestId;
}

int SavedViewsModel::removeView(const QString &viewId)
{
    if (!m_service) {
        setError(QStringLiteral("knowledge service is unavailable"));
        return -1;
    }
    const int requestId = m_service->removeView(viewId);
    if (requestId > 0) {
        m_pendingOperations.insert(requestId, PendingOperation{false, viewId});
    } else {
        setError(QStringLiteral("the saved view could not be removed"));
    }
    return requestId;
}

QVariantMap SavedViewsModel::view(int row) const
{
    if (row < 0 || row >= m_rows.size()) return {};
    return m_rows.at(row);
}

int SavedViewsModel::rowForId(const QString &viewId) const
{
    if (viewId.isEmpty()) return -1;
    for (int row = 0; row < m_rows.size(); ++row) {
        if (m_rows.at(row).value(QStringLiteral("view_id")).toString() == viewId)
            return row;
    }
    return -1;
}

QVariantMap SavedViewsModel::presentationFromView(const QVariantMap &view)
{
    const QVariant presentation = view.value(QStringLiteral("presentation"));
    if (presentation.metaType().id() == QMetaType::QVariantMap)
        return presentation.toMap();
    if (presentation.metaType().id() == QMetaType::QString
        && !presentation.toString().trimmed().isEmpty()) {
        const QJsonDocument document =
            QJsonDocument::fromJson(presentation.toString().toUtf8());
        if (document.isObject()) return document.object().toVariantMap();
    }
    const QVariant json = view.value(QStringLiteral("presentation_json"));
    if (json.metaType().id() == QMetaType::QString && !json.toString().trimmed().isEmpty()) {
        const QJsonDocument document = QJsonDocument::fromJson(json.toString().toUtf8());
        if (document.isObject()) return document.object().toVariantMap();
    }
    return {};
}

void SavedViewsModel::setError(const QString &error)
{
    if (m_error == error) return;
    m_error = error;
    emit errorChanged();
}

void SavedViewsModel::setLoading(bool loading)
{
    if (m_loading == loading) return;
    m_loading = loading;
    emit loadingChanged();
}

void SavedViewsModel::handleSavedViewsReady(int requestId, const QVariantList &rows)
{
    if (requestId != m_pendingRequestId) return; // a newer reload already started
    m_pendingRequestId = 0;
    QList<QVariantMap> loaded;
    loaded.reserve(rows.size());
    for (const QVariant &entry : rows) {
        if (entry.metaType().id() == QMetaType::QVariantMap)
            loaded.append(entry.toMap());
    }
    beginResetModel();
    m_rows = loaded;
    endResetModel();
    emit countChanged();
    setLoading(false);
}

void SavedViewsModel::handleOperationFinished(int requestId, bool ok, const QString &error)
{
    const auto pending = m_pendingOperations.find(requestId);
    if (pending == m_pendingOperations.end()) return;
    const PendingOperation operation = pending.value();
    m_pendingOperations.erase(pending);
    if (!ok) {
        setError(error.isEmpty() ? QStringLiteral("saved view operation failed") : error);
        return;
    }
    if (operation.clearModifiedOnSuccess && m_modified) setModified(false);
    if (!operation.clearActiveViewId.isEmpty()
        && m_activeViewId == operation.clearActiveViewId)
        setActiveViewId(QString());
}

void SavedViewsModel::handleSavedViewsChanged()
{
    reload();
}

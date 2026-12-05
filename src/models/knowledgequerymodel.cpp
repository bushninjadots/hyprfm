#include "models/knowledgequerymodel.h"

#include "services/knowledgeservice.h"

#include <QVariantList>

namespace {
constexpr int kMinPageSize = 1;
constexpr int kMaxPageSize = 1000;
constexpr int kDefaultPageSize = 200;

bool isSupportedViewType(const QString &viewType)
{
    return viewType == QStringLiteral("list") || viewType == QStringLiteral("board")
        || viewType == QStringLiteral("calendar") || viewType == QStringLiteral("gallery");
}
} // namespace

KnowledgeQueryModel::KnowledgeQueryModel(KnowledgeService *service, QObject *parent)
    : QAbstractListModel(parent)
    , m_service(service)
{
    if (!m_service) return;
    connect(m_service, &KnowledgeService::queryReady, this,
            &KnowledgeQueryModel::handleQueryReady);
    connect(m_service, &KnowledgeService::knowledgeBatchReady, this,
            &KnowledgeQueryModel::handleKnowledgeBatch);
    connect(m_service, &KnowledgeService::fileKnowledgeChanged, this,
            &KnowledgeQueryModel::handleFileKnowledgeChanged);
}

int KnowledgeQueryModel::rowCount(const QModelIndex &parent) const
{
    if (parent.isValid()) return 0;
    return m_rows.size();
}

QVariant KnowledgeQueryModel::data(const QModelIndex &index, int role) const
{
    if (!index.isValid() || index.row() < 0 || index.row() >= m_rows.size())
        return {};

    const QVariantMap &row = m_rows.at(index.row());
    switch (role) {
    case Qt::DisplayRole:
        return row.value(QStringLiteral("name"));
    case FileIdRole:
        return row.value(QStringLiteral("file_id"));
    case PathRole:
        return row.value(QStringLiteral("path"));
    case PathKeyRole:
        return row.value(QStringLiteral("path_key"));
    case NameRole:
        return row.value(QStringLiteral("name"));
    case RatingRole:
        return row.value(QStringLiteral("rating"));
    case TagsRole:
        return row.value(QStringLiteral("tags"));
    case TagNamesRole:
        return row.value(QStringLiteral("tag_names"));
    case ValuesRole:
        return row.value(QStringLiteral("values"));
    case PageCountRole:
        return row.value(QStringLiteral("page_count"));
    case MissingRole:
        return row.value(QStringLiteral("missing"));
    case MimeTypeRole:
        return row.value(QStringLiteral("mime_type"));
    case SizeBytesRole:
        return row.value(QStringLiteral("size_bytes"));
    case MTimeMsRole:
        return row.value(QStringLiteral("mtime_ms"));
    case IsDirRole:
        return row.value(QStringLiteral("is_dir"));
    default:
        return {};
    }
}

QHash<int, QByteArray> KnowledgeQueryModel::roleNames() const
{
    return {
        {FileIdRole, "fileId"},
        {PathRole, "path"},
        {PathKeyRole, "pathKey"},
        {NameRole, "name"},
        {RatingRole, "rating"},
        {TagsRole, "tags"},
        {TagNamesRole, "tagNames"},
        {ValuesRole, "values"},
        {PageCountRole, "pageCount"},
        {MissingRole, "missing"},
        {MimeTypeRole, "mimeType"},
        {SizeBytesRole, "sizeBytes"},
        {MTimeMsRole, "mtimeMs"},
        {IsDirRole, "isDir"},
    };
}

bool KnowledgeQueryModel::canFetchMore(const QModelIndex &parent) const
{
    if (parent.isValid() || !m_loaded || m_loading) return false;
    return m_rows.size() < m_count;
}

void KnowledgeQueryModel::fetchMore(const QModelIndex &parent)
{
    if (parent.isValid()) return;
    loadMore();
}

void KnowledgeQueryModel::setQuery(const QVariantMap &query)
{
    if (m_query == query) return;
    m_query = query;
    ++m_generation;
    m_pending.clear();
    m_invalidationRequests.clear();
    resetRows();
    m_loaded = false;
    setCount(0);
    setError(QString());
    setLoading(false);
    emit queryChanged();
}

void KnowledgeQueryModel::setViewType(const QString &viewType)
{
    if (!isSupportedViewType(viewType) || m_viewType == viewType) return;
    m_viewType = viewType;
    emit viewTypeChanged();
}

void KnowledgeQueryModel::setPageSize(int pageSize)
{
    pageSize = qBound(kMinPageSize, pageSize, kMaxPageSize);
    if (m_pageSize == pageSize) return;
    m_pageSize = pageSize;
    emit pageSizeChanged();
}

void KnowledgeQueryModel::refresh()
{
    if (!m_service) {
        setError(QStringLiteral("knowledge service is unavailable"));
        return;
    }
    ++m_generation;
    m_pending.clear();
    m_invalidationRequests.clear();
    resetRows();
    m_loaded = false;
    setCount(0);
    setError(QString());
    requestPage(false);
}

void KnowledgeQueryModel::loadMore()
{
    if (!canFetchMore(QModelIndex())) return;
    requestPage(true);
}

void KnowledgeQueryModel::clear()
{
    ++m_generation;
    m_pending.clear();
    m_invalidationRequests.clear();
    resetRows();
    m_loaded = false;
    setCount(0);
    setError(QString());
    setLoading(false);
}

void KnowledgeQueryModel::requestPage(bool append)
{
    if (!m_service) {
        setError(QStringLiteral("knowledge service is unavailable"));
        return;
    }
    const int offset = append ? m_rows.size() : 0;
    const int requestId = m_service->runQuery(m_query, m_pageSize, offset);
    if (requestId <= 0) {
        setError(QStringLiteral("the knowledge query could not be queued"));
        return;
    }
    m_pending.insert(requestId, PendingRequest{m_generation, append});
    setLoading(true);
}

void KnowledgeQueryModel::resetRows()
{
    if (m_rows.isEmpty()) return;
    beginResetModel();
    m_rows.clear();
    endResetModel();
}

void KnowledgeQueryModel::setLoading(bool loading)
{
    if (m_loading == loading) return;
    m_loading = loading;
    emit loadingChanged();
}

void KnowledgeQueryModel::setError(const QString &error)
{
    if (m_error == error) return;
    m_error = error;
    emit errorChanged();
}

void KnowledgeQueryModel::setCount(int count)
{
    if (m_count == count) return;
    m_count = count;
    emit countChanged();
}

int KnowledgeQueryModel::rowForKey(const QString &pathKey) const
{
    for (int row = 0; row < m_rows.size(); ++row) {
        if (m_rows.at(row).value(QStringLiteral("path_key")).toString() == pathKey)
            return row;
    }
    return -1;
}

void KnowledgeQueryModel::mergeKnowledge(QVariantMap *row, const QVariantMap &summary)
{
    static const QStringList keys = {
        QStringLiteral("rating"), QStringLiteral("missing"), QStringLiteral("tags"),
        QStringLiteral("tag_names"), QStringLiteral("values"), QStringLiteral("page_count"),
        QStringLiteral("pageCount"),
    };
    for (const QString &key : keys) {
        if (summary.contains(key)) row->insert(key, summary.value(key));
    }
}

void KnowledgeQueryModel::handleQueryReady(int requestId, const QVariantMap &result)
{
    const auto pending = m_pending.constFind(requestId);
    if (pending == m_pending.cend()) return; // stale or another model's request
    const PendingRequest request = pending.value();
    m_pending.erase(pending);
    if (request.generation != m_generation) return;

    const QString resultError = result.value(QStringLiteral("error")).toString();
    const QVariantList rows = result.value(QStringLiteral("rows")).toList();

    if (request.append) {
        QList<QVariantMap> appended;
        appended.reserve(rows.size());
        for (const QVariant &entry : rows) {
            if (entry.metaType().id() == QMetaType::QVariantMap)
                appended.append(entry.toMap());
        }
        if (!appended.isEmpty()) {
            const int first = m_rows.size();
            beginInsertRows(QModelIndex(), first, first + appended.size() - 1);
            m_rows.append(appended);
            endInsertRows();
        }
        setError(resultError);
        if (resultError.isEmpty()) setCount(result.value(QStringLiteral("total")).toInt());
    } else {
        QList<QVariantMap> loaded;
        loaded.reserve(rows.size());
        for (const QVariant &entry : rows) {
            if (entry.metaType().id() == QMetaType::QVariantMap)
                loaded.append(entry.toMap());
        }
        beginResetModel();
        m_rows = loaded;
        endResetModel();
        setError(resultError);
        setCount(resultError.isEmpty() ? result.value(QStringLiteral("total")).toInt() : 0);
    }

    m_loaded = true;
    setLoading(false);
}

void KnowledgeQueryModel::handleKnowledgeBatch(int requestId, const QVariantList &rows)
{
    const auto invalidation = m_invalidationRequests.constFind(requestId);
    if (invalidation == m_invalidationRequests.cend()) return;
    const QString pathKey = invalidation.value();
    m_invalidationRequests.erase(invalidation);

    const int row = rowForKey(pathKey);
    if (row < 0 || rows.isEmpty()) return;
    if (rows.first().metaType().id() != QMetaType::QVariantMap) return;

    mergeKnowledge(&m_rows[row], rows.first().toMap());
    const QModelIndex changed = index(row, 0);
    emit dataChanged(changed, changed);
}

void KnowledgeQueryModel::handleFileKnowledgeChanged(const QString &pathKey)
{
    const int row = rowForKey(pathKey);
    if (row < 0 || !m_service) return;
    emit rowInvalidated(row);

    const int requestId = m_service->requestKnowledge({pathKey});
    if (requestId > 0) m_invalidationRequests.insert(requestId, pathKey);
}

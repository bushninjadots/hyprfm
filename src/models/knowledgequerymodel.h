#pragma once

#include <QAbstractListModel>
#include <QHash>
#include <QList>
#include <QVariantMap>

class KnowledgeService;

// Asynchronous, paged result model for one validated knowledge query AST.
// It never touches SQL or the store directly: refresh()/loadMore() enqueue a
// request on KnowledgeService and apply only the current generation's result.
// Rows are lean QVariantMaps; no per-row QObject is created.
class KnowledgeQueryModel : public QAbstractListModel
{
    Q_OBJECT
    Q_PROPERTY(QVariantMap query READ query WRITE setQuery NOTIFY queryChanged)
    Q_PROPERTY(QString viewType READ viewType WRITE setViewType NOTIFY viewTypeChanged)
    Q_PROPERTY(bool loading READ loading NOTIFY loadingChanged)
    Q_PROPERTY(QString error READ error NOTIFY errorChanged)
    Q_PROPERTY(int count READ count NOTIFY countChanged)
    Q_PROPERTY(int pageSize READ pageSize WRITE setPageSize NOTIFY pageSizeChanged)

public:
    enum Roles {
        FileIdRole = Qt::UserRole + 1,
        PathRole,
        PathKeyRole,
        NameRole,
        RatingRole,
        TagsRole,
        TagNamesRole,
        ValuesRole,
        PageCountRole,
        MissingRole,
        MimeTypeRole,
        SizeBytesRole,
        MTimeMsRole,
        IsDirRole,
    };
    Q_ENUM(Roles)

    explicit KnowledgeQueryModel(KnowledgeService *service, QObject *parent = nullptr);

    int rowCount(const QModelIndex &parent = QModelIndex()) const override;
    QVariant data(const QModelIndex &index, int role = Qt::DisplayRole) const override;
    QHash<int, QByteArray> roleNames() const override;
    bool canFetchMore(const QModelIndex &parent = QModelIndex()) const override;
    void fetchMore(const QModelIndex &parent = QModelIndex()) override;

    QVariantMap query() const { return m_query; }
    void setQuery(const QVariantMap &query);
    QString viewType() const { return m_viewType; }
    void setViewType(const QString &viewType);
    bool loading() const { return m_loading; }
    QString error() const { return m_error; }
    int count() const { return m_count; }
    int pageSize() const { return m_pageSize; }
    void setPageSize(int pageSize);

    Q_INVOKABLE void refresh();
    Q_INVOKABLE void loadMore();
    Q_INVOKABLE void clear();

signals:
    void queryChanged();
    void viewTypeChanged();
    void loadingChanged();
    void errorChanged();
    void countChanged();
    void pageSizeChanged();
    void rowInvalidated(int row);

private:
    struct PendingRequest
    {
        quint64 generation = 0;
        bool append = false;
    };

    void requestPage(bool append);
    void resetRows();
    void setLoading(bool loading);
    void setError(const QString &error);
    void setCount(int count);
    int rowForKey(const QString &pathKey) const;
    static void mergeKnowledge(QVariantMap *row, const QVariantMap &summary);

    void handleQueryReady(int requestId, const QVariantMap &result);
    void handleKnowledgeBatch(int requestId, const QVariantList &rows);
    void handleFileKnowledgeChanged(const QString &pathKey);

    KnowledgeService *m_service = nullptr;
    QVariantMap m_query;
    QString m_viewType = QStringLiteral("list");
    QString m_error;
    bool m_loading = false;
    bool m_loaded = false;
    int m_count = 0;
    int m_pageSize = 200;
    quint64 m_generation = 0;
    QList<QVariantMap> m_rows;
    QHash<int, PendingRequest> m_pending;
    QHash<int, QString> m_invalidationRequests;
};

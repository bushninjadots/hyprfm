#pragma once

#include <QAbstractListModel>
#include <QList>
#include <QSet>
#include <QVariantMap>

class KnowledgeService;

// List of persisted saved views from KnowledgeService. The store owns schema
// validation and ordering; this model mirrors the rows and forwards CRUD.
// `scope` is "folder" or "all" and lives inside presentation JSON because the
// v1 saved_views schema has no scope column.
class SavedViewsModel : public QAbstractListModel
{
    Q_OBJECT
    Q_PROPERTY(int count READ count NOTIFY countChanged)
    Q_PROPERTY(QString error READ error NOTIFY errorChanged)
    Q_PROPERTY(bool loading READ loading NOTIFY loadingChanged)
    Q_PROPERTY(QString activeViewId READ activeViewId WRITE setActiveViewId
                   NOTIFY activeViewIdChanged)
    Q_PROPERTY(bool modified READ modified WRITE setModified NOTIFY modifiedChanged)

public:
    enum Roles {
        ViewIdRole = Qt::UserRole + 1,
        NameRole,
        ViewTypeRole,
        ScopeRole,
        QueryRole,
        PresentationRole,
        SortOrderRole,
    };
    Q_ENUM(Roles)

    explicit SavedViewsModel(KnowledgeService *service, QObject *parent = nullptr);

    int rowCount(const QModelIndex &parent = QModelIndex()) const override;
    QVariant data(const QModelIndex &index, int role = Qt::DisplayRole) const override;
    QHash<int, QByteArray> roleNames() const override;

    int count() const { return m_rows.size(); }
    QString error() const { return m_error; }
    bool loading() const { return m_loading; }
    QString activeViewId() const { return m_activeViewId; }
    void setActiveViewId(const QString &viewId);
    bool modified() const { return m_modified; }
    void setModified(bool modified);

    Q_INVOKABLE void reload();
    Q_INVOKABLE int saveView(const QVariantMap &view, bool clearModifiedOnSuccess = true);
    Q_INVOKABLE int removeView(const QString &viewId);
    Q_INVOKABLE QVariantMap view(int row) const;
    Q_INVOKABLE int rowForId(const QString &viewId) const;

signals:
    void countChanged();
    void errorChanged();
    void loadingChanged();
    void activeViewIdChanged();
    void modifiedChanged();

private:
    struct PendingOperation {
        bool clearModifiedOnSuccess = false;
        QString clearActiveViewId;
    };

    static QVariantMap presentationFromView(const QVariantMap &view);
    void setError(const QString &error);
    void setLoading(bool loading);
    void handleSavedViewsReady(int requestId, const QVariantList &rows);
    void handleOperationFinished(int requestId, bool ok, const QString &error);
    void handleSavedViewsChanged();

    KnowledgeService *m_service = nullptr;
    QList<QVariantMap> m_rows;
    QString m_error;
    QString m_activeViewId;
    bool m_modified = false;
    bool m_loading = false;
    int m_pendingRequestId = 0;
    QHash<int, PendingOperation> m_pendingOperations;
};

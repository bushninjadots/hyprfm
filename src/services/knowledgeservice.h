#pragma once

#include <QObject>
#include <QString>
#include <QStringList>
#include <QUrl>
#include <QVariant>
#include <QVariantList>
#include <QVariantMap>
#include <atomic>

class QThread;
class KnowledgeServiceWorker;

// Asynchronous QML-facing facade for the serialized local KnowledgeStore.
// Calls only enqueue requests; all store access happens on one dedicated thread.
class KnowledgeService : public QObject
{
    Q_OBJECT
    Q_PROPERTY(bool ready READ ready NOTIFY databaseReadyChanged)
    Q_PROPERTY(QString error READ error NOTIFY databaseErrorChanged)

public:
    explicit KnowledgeService(QObject *parent = nullptr);
    explicit KnowledgeService(const QString &dbPath, QObject *parent = nullptr);
    ~KnowledgeService() override;

    bool ready() const { return m_ready; }
    QString error() const { return m_error; }
    // {path, size, folder, backupFolder} for the Settings → Knowledge page.
    // size includes the live -wal file; -shm is only the shared-memory index.
    Q_INVOKABLE QVariantMap databaseInfo() const;
    Q_INVOKABLE QUrl databaseFolderUrl() const;
    // One consistent online copy under <db folder>/backups, built on the
    // worker with VACUUM INTO. databaseBackupReady reports the path or error.
    Q_INVOKABLE int backupDatabase();

    Q_INVOKABLE int setRating(const QString &path, int rating);
    Q_INVOKABLE int addTag(const QString &path, const QString &tag, int slot = -1);
    Q_INVOKABLE int removeTag(const QString &path, const QString &tag);
    // `tag` is the store's stable tag_id, as returned in each knowledge row.
    Q_INVOKABLE int setTagColor(const QString &tag, int slot);
    Q_INVOKABLE int defineProperty(const QString &key, const QString &label,
                                   const QString &type, const QVariantList &options = {});
    Q_INVOKABLE int setValue(const QString &path, const QString &key, const QVariant &value);
    // expectedUpdatedMs < 0 = unconditional. Otherwise the store writes only if
    // the page is still at that version; pageSaved reports saved or conflict.
    Q_INVOKABLE int savePage(const QString &path, const QString &markdown, qint64 expectedUpdatedMs = -1);
    Q_INVOKABLE int saveView(const QVariantMap &view);
    Q_INVOKABLE int removeView(const QString &viewId);
    Q_INVOKABLE int relinkFile(const QString &oldPath, const QString &newPath);

    Q_INVOKABLE int requestKnowledge(const QStringList &paths);
    Q_INVOKABLE int requestPage(const QString &path);
    Q_INVOKABLE int requestTags();
    Q_INVOKABLE int requestSavedViews();
    Q_INVOKABLE int requestPropertyDefinitions();
    // Validates and compiles a versioned filter AST on the store thread.
    // The result is {rows: QVariantList, total: int} and carries an `error`
    // string on failure; this call never blocks the GUI thread.
    Q_INVOKABLE int runQuery(const QVariantMap &ast, int limit, int offset);
    // The canonical key a path is stored under (symlinks resolved), so a
    // folder scope typed or browsed through an alias still matches.
    Q_INVOKABLE QString pathKeyFor(const QString &path) const;

signals:
    void fileKnowledgeChanged(const QString &pathKey);
    void savedViewsChanged();
    void propertyDefinitionsChanged();
    void databaseReadyChanged();
    void databaseErrorChanged();
    void databaseBackupReady(int requestId, const QString &path, const QString &error);

    void operationFinished(int requestId, bool ok, const QString &error);
    void knowledgeBatchReady(int requestId, const QVariantList &rows);
    void savedViewsReady(int requestId, const QVariantList &rows);
    void definitionsReady(int requestId, const QVariantList &rows);
    void tagsReady(int requestId, const QVariantList &tags);
    // page: {path, markdown, updated_ms, exists}; updated_ms is 0 for no page.
    void pageReady(int requestId, const QVariantMap &page);
    void queryReady(int requestId, const QVariantMap &result);
    // result: {path, status: "saved"|"conflict"|"failed", updated_ms, markdown, error}.
    // On conflict, markdown/updated_ms are the stored page. Emitted before
    // operationFinished (which reports ok=false, error "conflict" for a conflict).
    void pageSaved(int requestId, const QVariantMap &result);

    // Diagnostic/test seam: the argument is the executing worker QThread.
    void operationStarted(int requestId, QThread *executingThread);

    void dispatchRequest(int requestId, int operation, const QVariantMap &payload);

private slots:
    void setDatabaseReady(bool ready);
    void setDatabaseError(const QString &error);

private:
    int enqueue(int operation, QVariantMap payload);
    int enqueuePathOperation(int operation, QVariantMap payload, const QStringList &paths);
    int nextRequestId();

    QThread *m_thread = nullptr;
    KnowledgeServiceWorker *m_worker = nullptr;
    QString m_dbPath;
    std::atomic<int> m_requestId{0};
    bool m_ready = false;
    QString m_error;
};

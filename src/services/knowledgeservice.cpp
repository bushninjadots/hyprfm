#include "knowledgeservice.h"

#include "knowledgestore.h"

#include <QMetaObject>
#include <QStandardPaths>
#include <QUrl>
#include <QThread>
#include <QVariantList>
#include <QDateTime>
#include <QDir>
#include <QFileInfo>

namespace {

enum Operation {
    SetRating = 1,
    AddTag,
    RemoveTag,
    SetTagColor,
    DefineProperty,
    SetValue,
    SavePage,
    SaveView,
    RelinkFile,
    RequestKnowledge,
    RequestSavedViews,
    RequestPropertyDefinitions,
    RequestTags,
    RequestPage,
    RemoveView,
    RunQuery,
    BackupDatabase,
};

QString defaultDatabasePath()
{
    return QStandardPaths::writableLocation(QStandardPaths::AppDataLocation)
        + QStringLiteral("/knowledge.sqlite");
}

bool isLocalAbsoluteFilePath(const QString &path)
{
    if (!path.startsWith(QLatin1Char('/'))) return false;
    const QUrl url(path, QUrl::TolerantMode);
    return url.scheme().isEmpty() && url.host().isEmpty();
}

} // namespace

class KnowledgeServiceWorker final : public QObject
{
    Q_OBJECT
public:
    explicit KnowledgeServiceWorker(QString dbPath) : m_dbPath(std::move(dbPath)) {}
    ~KnowledgeServiceWorker() override { delete m_store; }

public slots:
    void initialize()
    {
        Q_ASSERT(QThread::currentThread() == thread());
        m_store = new KnowledgeStore(m_dbPath);
        QString error;
        const bool ok = m_store->open(&error);
        emit databaseStateChanged(ok, ok ? QString() : error);
    }

    void shutdown()
    {
        Q_ASSERT(QThread::currentThread() == thread());
        delete m_store;
        m_store = nullptr;
    }

    void handleRequest(int id, int operation, const QVariantMap &p)
    {
        Q_ASSERT(QThread::currentThread() == thread());
        emit operationStarted(id, QThread::currentThread());

        if (!m_store || !m_store->isOpen()) {
            const QString error = m_store && !m_store->lastError().isEmpty()
                ? m_store->lastError() : QStringLiteral("knowledge database is not ready");
            emitEmptyResult(id, operation, p, error);
            emit operationFinished(id, false, error);
            return;
        }

        QString error;
        bool ok = false;
        QString changedPath;
        switch (operation) {
        case SetRating: {
            const QString path = p.value(QStringLiteral("path")).toString();
            if (p.value(QStringLiteral("rating")).toInt() < 0
                || p.value(QStringLiteral("rating")).toInt() > 5) {
                error = QStringLiteral("rating must be between 0 and 5");
                break;
            }
            const QString fileId = m_store->fileIdForPath(path, &error);
            ok = !fileId.isEmpty() && m_store->setRating(fileId, p.value(QStringLiteral("rating")).toInt(), &error);
            if (ok) changedPath = KnowledgeStore::normalizePathKey(path);
            break;
        }
        case AddTag:
        case RemoveTag: {
            const QString path = p.value(QStringLiteral("path")).toString();
            const QString tag = p.value(QStringLiteral("tag")).toString();
            const QString fileId = m_store->fileIdForPath(path, &error);
            if (!fileId.isEmpty()) {
                ok = operation == AddTag
                    ? m_store->setTag(fileId, tag, p.value(QStringLiteral("slot")).toInt(), &error)
                    : m_store->removeTag(fileId, tag, &error);
            }
            if (ok) changedPath = KnowledgeStore::normalizePathKey(path);
            break;
        }
        case SetTagColor:
            ok = m_store->setTagColor(p.value(QStringLiteral("tag")).toString(),
                                      p.value(QStringLiteral("slot")).toInt(), &error);
            break;
        case DefineProperty: {
            const QString key = p.value(QStringLiteral("key")).toString();
            const QString label = p.value(QStringLiteral("label")).toString();
            const QString type = p.value(QStringLiteral("type")).toString();
            const QVariantList options = p.value(QStringLiteral("options")).toList();
            ok = m_store->defineProperty(key, label, type, options, &error);
            if (ok) emit propertyDefinitionsChanged();
            break;
        }
        case SetValue: {
            const QString path = p.value(QStringLiteral("path")).toString();
            const QString fileId = m_store->fileIdForPath(path, &error);
            if (!fileId.isEmpty()) {
                ok = m_store->setValue(fileId, p.value(QStringLiteral("key")).toString(),
                                       p.value(QStringLiteral("value")), &error);
            }
            if (ok) changedPath = KnowledgeStore::normalizePathKey(path);
            break;
        }
        case SavePage: {
            const QString path = p.value(QStringLiteral("path")).toString();
            const qint64 expected = p.value(QStringLiteral("expected"), qint64(-1)).toLongLong();
            const QString fileId = m_store->fileIdForPath(path, &error);
            KnowledgeStore::PageSaveResult saved;
            if (!fileId.isEmpty())
                saved = m_store->savePageIfVersion(fileId, p.value(QStringLiteral("markdown")).toString(),
                                                   expected, &error);
            ok = saved.status == KnowledgeStore::PageSaveStatus::Saved;
            const bool conflict = saved.status == KnowledgeStore::PageSaveStatus::Conflict;
            if (conflict)
                error = QStringLiteral("conflict");
            emit pageSaved(id, QVariantMap{
                {QStringLiteral("path"), path},
                {QStringLiteral("status"), ok ? QStringLiteral("saved") : conflict ? QStringLiteral("conflict") : QStringLiteral("failed")},
                {QStringLiteral("updated_ms"), saved.updatedMs},
                {QStringLiteral("markdown"), saved.currentMarkdown},
                {QStringLiteral("error"), ok ? QString() : error}});
            if (ok) changedPath = KnowledgeStore::normalizePathKey(path);
            break;
        }
        case SaveView:
            ok = m_store->saveView(p.value(QStringLiteral("view")).toMap(), &error);
            if (ok) emit savedViewsChanged();
            break;
        case RemoveView:
            ok = m_store->removeView(p.value(QStringLiteral("viewId")).toString(), &error);
            if (ok) emit savedViewsChanged();
            break;
        case RelinkFile: {
            const QString oldPath = p.value(QStringLiteral("oldPath")).toString();
            const QString newPath = p.value(QStringLiteral("newPath")).toString();
            ok = m_store->relinkFile(oldPath, newPath, &error);
            if (ok) {
                emit fileKnowledgeChanged(KnowledgeStore::normalizePathKey(oldPath));
                changedPath = KnowledgeStore::normalizePathKey(newPath);
            }
            break;
        }
        case RequestKnowledge: {
            QVariantList rows;
            const QStringList paths = p.value(QStringLiteral("paths")).toStringList();
            rows.reserve(paths.size());
            for (const QString &path : paths) {
                QString rowError;
                rows.append(m_store->knowledgeForPath(path, &rowError));
                if (!rowError.isEmpty() && error.isEmpty()) error = rowError;
            }
            ok = error.isEmpty();
            emit knowledgeBatchReady(id, rows);
            break;
        }
        case RequestPage: {
            // R23b: a non-creating lookup, and nothing at all for non-local
            // paths (normalizePathKey would turn sftp:// into a bogus local key).
            const QString path = p.value(QStringLiteral("path")).toString();
            QVariantMap page = isLocalAbsoluteFilePath(path) ? m_store->pageRecordForPath(path, &error) : QVariantMap();
            page.insert(QStringLiteral("path"), path);
            if (!page.contains(QStringLiteral("markdown"))) {
                page.insert(QStringLiteral("markdown"), QString());
                page.insert(QStringLiteral("updated_ms"), qint64(0));
                page.insert(QStringLiteral("exists"), false);
            }
            ok = error.isEmpty();
            emit pageReady(id, page);
            break;
        }
        case RequestTags: {
            const QVariantList rows = m_store->tags(&error);
            ok = error.isEmpty();
            emit tagsReady(id, rows);
            break;
        }
        case RequestSavedViews: {
            const QVariantList rows = m_store->savedViews(&error);
            ok = error.isEmpty();
            emit savedViewsReady(id, rows);
            break;
        }
        case RequestPropertyDefinitions: {
            const QVariantList rows = m_store->propertyDefinitions(&error);
            ok = error.isEmpty();
            emit definitionsReady(id, rows);
            break;
        }
        case RunQuery: {
            const QVariantMap result = m_store->query(
                p.value(QStringLiteral("ast")).toMap(),
                p.value(QStringLiteral("limit")).toInt(),
                p.value(QStringLiteral("offset")).toInt(), &error);
            ok = error.isEmpty() && result.value(QStringLiteral("error")).toString().isEmpty();
            emit queryReady(id, result);
            break;
        }
        case BackupDatabase: {
            const QFileInfo dbInfo(m_dbPath);
            const QString backupFolder = dbInfo.absolutePath() + QStringLiteral("/backups");
            const QString base = backupFolder + QStringLiteral("/knowledge-")
                + QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd-HHmmss"));
            QString destination = base + QStringLiteral(".sqlite");
            // Two backups in the same second must not overwrite each other.
            for (int n = 1; QFileInfo::exists(destination); ++n)
                destination = base + QStringLiteral("-%1.sqlite").arg(n);
            ok = m_store->backupTo(destination, &error);
            emit databaseBackupReady(id, ok ? destination : QString(), ok ? QString() : error);
            break;
        }
        default:
            error = QStringLiteral("unknown knowledge request");
            break;
        }

        if (!changedPath.isEmpty()) emit fileKnowledgeChanged(changedPath);
        emit operationFinished(id, ok, ok ? QString() : (error.isEmpty() ? QStringLiteral("knowledge operation failed") : error));
    }

signals:
    void databaseStateChanged(bool ready, const QString &error);
    void fileKnowledgeChanged(const QString &pathKey);
    void savedViewsChanged();
    void propertyDefinitionsChanged();
    void operationFinished(int requestId, bool ok, const QString &error);
    void knowledgeBatchReady(int requestId, const QVariantList &rows);
    void savedViewsReady(int requestId, const QVariantList &rows);
    void definitionsReady(int requestId, const QVariantList &rows);
    void tagsReady(int requestId, const QVariantList &tags);
    void pageReady(int requestId, const QVariantMap &page);
    void queryReady(int requestId, const QVariantMap &result);
    void pageSaved(int requestId, const QVariantMap &result);
    void databaseBackupReady(int requestId, const QString &path, const QString &error);
    void operationStarted(int requestId, QThread *executingThread);

private:
    void emitEmptyResult(int id, int operation, const QVariantMap &payload,
                         const QString &error)
    {
        if (operation == RequestKnowledge) emit knowledgeBatchReady(id, {});
        else if (operation == RequestPage)
            emit pageReady(id, QVariantMap{{QStringLiteral("path"), payload.value(QStringLiteral("path")).toString()},
                                           {QStringLiteral("markdown"), QString()},
                                           {QStringLiteral("updated_ms"), qint64(0)},
                                           {QStringLiteral("exists"), false}});
        else if (operation == SavePage)
            emit pageSaved(id, QVariantMap{{QStringLiteral("path"), payload.value(QStringLiteral("path")).toString()},
                                           {QStringLiteral("status"), QStringLiteral("failed")},
                                           {QStringLiteral("updated_ms"), qint64(0)},
                                           {QStringLiteral("markdown"), QString()},
                                           {QStringLiteral("error"), error.isEmpty() ? QStringLiteral("knowledge store unavailable") : error}});
        else if (operation == RequestTags) emit tagsReady(id, {});
        else if (operation == RequestSavedViews) emit savedViewsReady(id, {});
        else if (operation == RequestPropertyDefinitions) emit definitionsReady(id, {});
        else if (operation == BackupDatabase) emit databaseBackupReady(id, {}, error);
        else if (operation == RunQuery)
            emit queryReady(id, {{QStringLiteral("rows"), QVariantList()},
                                 {QStringLiteral("total"), 0},
                                 {QStringLiteral("error"), error}});
    }

    QString m_dbPath;
    KnowledgeStore *m_store = nullptr;
};

KnowledgeService::KnowledgeService(QObject *parent)
    : KnowledgeService(QString(), parent)
{
}

KnowledgeService::KnowledgeService(const QString &dbPath, QObject *parent)
    : QObject(parent)
    , m_thread(new QThread(this))
    , m_worker(new KnowledgeServiceWorker(dbPath.isEmpty() ? defaultDatabasePath() : dbPath))
    , m_dbPath(dbPath.isEmpty() ? defaultDatabasePath() : dbPath)
{
    m_worker->moveToThread(m_thread);
    connect(m_thread, &QThread::started, m_worker, &KnowledgeServiceWorker::initialize);
    connect(m_thread, &QThread::finished, m_worker, &QObject::deleteLater);
    connect(this, &KnowledgeService::dispatchRequest,
            m_worker, &KnowledgeServiceWorker::handleRequest, Qt::QueuedConnection);
    connect(m_worker, &KnowledgeServiceWorker::databaseStateChanged,
            this, &KnowledgeService::setDatabaseReady, Qt::QueuedConnection);
    connect(m_worker, &KnowledgeServiceWorker::databaseStateChanged,
            this, [this](bool, const QString &error) { setDatabaseError(error); }, Qt::QueuedConnection);
    connect(m_worker, &KnowledgeServiceWorker::fileKnowledgeChanged,
            this, &KnowledgeService::fileKnowledgeChanged, Qt::QueuedConnection);
    connect(m_worker, &KnowledgeServiceWorker::savedViewsChanged,
            this, &KnowledgeService::savedViewsChanged, Qt::QueuedConnection);
    connect(m_worker, &KnowledgeServiceWorker::propertyDefinitionsChanged,
            this, &KnowledgeService::propertyDefinitionsChanged, Qt::QueuedConnection);
    connect(m_worker, &KnowledgeServiceWorker::operationFinished,
            this, &KnowledgeService::operationFinished, Qt::QueuedConnection);
    connect(m_worker, &KnowledgeServiceWorker::knowledgeBatchReady,
            this, &KnowledgeService::knowledgeBatchReady, Qt::QueuedConnection);
    connect(m_worker, &KnowledgeServiceWorker::savedViewsReady,
            this, &KnowledgeService::savedViewsReady, Qt::QueuedConnection);
    connect(m_worker, &KnowledgeServiceWorker::definitionsReady,
            this, &KnowledgeService::definitionsReady, Qt::QueuedConnection);
    connect(m_worker, &KnowledgeServiceWorker::tagsReady,
            this, &KnowledgeService::tagsReady, Qt::QueuedConnection);
    connect(m_worker, &KnowledgeServiceWorker::pageSaved,
            this, &KnowledgeService::pageSaved, Qt::QueuedConnection);
    connect(m_worker, &KnowledgeServiceWorker::pageReady,
            this, &KnowledgeService::pageReady, Qt::QueuedConnection);
    connect(m_worker, &KnowledgeServiceWorker::queryReady,
            this, &KnowledgeService::queryReady, Qt::QueuedConnection);
    connect(m_worker, &KnowledgeServiceWorker::databaseBackupReady,
            this, &KnowledgeService::databaseBackupReady, Qt::QueuedConnection);
    connect(m_worker, &KnowledgeServiceWorker::operationStarted,
            this, &KnowledgeService::operationStarted, Qt::QueuedConnection);
    m_thread->start();
}

KnowledgeService::~KnowledgeService()
{
    if (!m_thread || !m_thread->isRunning()) return;
    if (m_worker && QThread::currentThread() != m_thread)
        QMetaObject::invokeMethod(m_worker, "shutdown", Qt::BlockingQueuedConnection);
    m_thread->quit();
    m_thread->wait();
}

int KnowledgeService::nextRequestId()
{
    int id = m_requestId.fetch_add(1, std::memory_order_relaxed) + 1;
    if (id <= 0) {
        m_requestId.store(1, std::memory_order_relaxed);
        id = 1;
    }
    return id;
}

int KnowledgeService::enqueue(int operation, QVariantMap payload)
{
    const int id = nextRequestId();
    emit dispatchRequest(id, operation, payload);
    return id;
}

int KnowledgeService::enqueuePathOperation(int operation, QVariantMap payload, const QStringList &paths)
{
    for (const QString &path : paths) {
        if (isLocalAbsoluteFilePath(path)) continue;

        const int id = nextRequestId();
        QMetaObject::invokeMethod(this, [this, id, operation, path] {
            if (operation == SavePage)
                emit pageSaved(id, QVariantMap{{QStringLiteral("path"), path},
                                               {QStringLiteral("status"), QStringLiteral("failed")},
                                               {QStringLiteral("updated_ms"), qint64(0)},
                                               {QStringLiteral("markdown"), QString()},
                                               {QStringLiteral("error"), QStringLiteral("read-only path")}});
            emit operationFinished(id, false, QStringLiteral("read-only path"));
        }, Qt::QueuedConnection);
        return id;
    }
    return enqueue(operation, std::move(payload));
}

int KnowledgeService::setRating(const QString &path, int rating)
{
    return enqueuePathOperation(SetRating, {{QStringLiteral("path"), path}, {QStringLiteral("rating"), rating}}, {path});
}

int KnowledgeService::addTag(const QString &path, const QString &tag, int slot)
{
    return enqueuePathOperation(AddTag, {{QStringLiteral("path"), path}, {QStringLiteral("tag"), tag}, {QStringLiteral("slot"), slot}}, {path});
}

int KnowledgeService::removeTag(const QString &path, const QString &tag)
{
    return enqueuePathOperation(RemoveTag, {{QStringLiteral("path"), path}, {QStringLiteral("tag"), tag}}, {path});
}

int KnowledgeService::setTagColor(const QString &tag, int slot)
{
    return enqueue(SetTagColor, {{QStringLiteral("tag"), tag}, {QStringLiteral("slot"), slot}});
}

int KnowledgeService::defineProperty(const QString &key, const QString &label,
                                     const QString &type, const QVariantList &options)
{
    return enqueue(DefineProperty, {{QStringLiteral("key"), key}, {QStringLiteral("label"), label},
                                    {QStringLiteral("type"), type}, {QStringLiteral("options"), options}});
}

int KnowledgeService::setValue(const QString &path, const QString &key, const QVariant &value)
{
    return enqueuePathOperation(SetValue, {{QStringLiteral("path"), path}, {QStringLiteral("key"), key}, {QStringLiteral("value"), value}}, {path});
}

int KnowledgeService::savePage(const QString &path, const QString &markdown, qint64 expectedUpdatedMs)
{
    return enqueuePathOperation(SavePage, {{QStringLiteral("path"), path}, {QStringLiteral("markdown"), markdown},
                                           {QStringLiteral("expected"), expectedUpdatedMs}}, {path});
}

int KnowledgeService::saveView(const QVariantMap &view)
{
    return enqueue(SaveView, {{QStringLiteral("view"), view}});
}

int KnowledgeService::removeView(const QString &viewId)
{
    return enqueue(RemoveView, {{QStringLiteral("viewId"), viewId}});
}

int KnowledgeService::relinkFile(const QString &oldPath, const QString &newPath)
{
    return enqueuePathOperation(RelinkFile,
                                {{QStringLiteral("oldPath"), oldPath}, {QStringLiteral("newPath"), newPath}},
                                {oldPath, newPath});
}

int KnowledgeService::requestKnowledge(const QStringList &paths)
{
    return enqueue(RequestKnowledge, {{QStringLiteral("paths"), paths}});
}

int KnowledgeService::requestPage(const QString &path)
{
    return enqueue(RequestPage, {{QStringLiteral("path"), path}});
}

int KnowledgeService::requestTags()
{
    return enqueue(RequestTags, {});
}

int KnowledgeService::requestSavedViews()
{
    return enqueue(RequestSavedViews, {});
}

int KnowledgeService::requestPropertyDefinitions()
{
    return enqueue(RequestPropertyDefinitions, {});
}

QVariantMap KnowledgeService::databaseInfo() const
{
    const QFileInfo info(m_dbPath);
    qint64 size = info.exists() ? info.size() : 0;
    const QFileInfo wal(m_dbPath + QStringLiteral("-wal"));
    if (wal.exists())
        size += wal.size();
    return {
        {QStringLiteral("path"), m_dbPath},
        {QStringLiteral("size"), size},
        {QStringLiteral("folder"), info.absolutePath()},
        {QStringLiteral("backupFolder"), info.absolutePath() + QStringLiteral("/backups")},
    };
}

QUrl KnowledgeService::databaseFolderUrl() const
{
    return QUrl::fromLocalFile(QFileInfo(m_dbPath).absolutePath());
}

int KnowledgeService::backupDatabase()
{
    return enqueue(BackupDatabase, {});
}

QString KnowledgeService::pathKeyFor(const QString &path) const
{
    return KnowledgeStore::normalizePathKey(path);
}

int KnowledgeService::runQuery(const QVariantMap &ast, int limit, int offset)
{
    return enqueue(RunQuery, {{QStringLiteral("ast"), ast},
                              {QStringLiteral("limit"), limit},
                              {QStringLiteral("offset"), offset}});
}

void KnowledgeService::setDatabaseReady(bool ready)
{
    if (m_ready == ready) return;
    m_ready = ready;
    emit databaseReadyChanged();
}

void KnowledgeService::setDatabaseError(const QString &error)
{
    if (m_error == error) return;
    m_error = error;
    emit databaseErrorChanged();
}

#include "knowledgeservice.moc"

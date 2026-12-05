#pragma once

#include <QObject>
#include <QSqlDatabase>
#include <QString>
#include <QStringList>
#include <QVariant>
#include <QVariantList>
#include <QVariantMap>

class QSqlQuery;
class QThread;

// Versioned SQLite store for the local knowledge layer. This is the only class
// in the application that holds a SQL connection; everything else talks to it
// through these methods. It is deliberately not QML-facing: KnowledgeService
// (Task 3) owns the worker thread and the async facade.
//
// A store instance owns exactly one named QSqlDatabase connection, created,
// used and destroyed on the thread that constructed it. Errors are returned as
// human-readable strings and never abort the process. All SQL is parameterized
// and the only interpolated identifiers are fixed strings from this file.
class KnowledgeStore : public QObject
{
    Q_OBJECT

public:
    static constexpr int kSchemaVersion = 1;

    explicit KnowledgeStore(const QString &dbPath, QObject *parent = nullptr);
    ~KnowledgeStore() override;

    // Opens (creating the parent directory if needed) and migrates the database
    // to kSchemaVersion. A schema newer than this build is refused rather than
    // downgraded. Returns false with an error instead of throwing.
    bool open(QString *error = nullptr);
    void close();
    bool isOpen() const;
    QString databasePath() const;
    QString connectionName() const;
    QString lastError() const;

    // -1 when no database is open. PRAGMA user_version is the only schema
    // version source; there is no schema_migrations table.
    int userVersion() const;
    bool migrate(QString *error = nullptr);

    // Identity. fileIdForPath() normalizes the path key and creates a bare file
    // row on first use, so callers can attach knowledge to a path they have
    // only seen from the filesystem model. Returns an empty string on error.
    QString fileIdForPath(const QString &path, QString *error = nullptr);
    bool upsertFile(const QString &path, qint64 size, qint64 mtimeMs, const QString &mime,
                    QString *error = nullptr);
    // Renames the identity behind oldPath to newPath, keeping file_id, rating,
    // tags, values and pages. Refuses to merge onto a path that is already
    // registered: identical content is a relink hint, never a unique identity.
    bool relinkFile(const QString &oldPath, const QString &newPath, QString *error = nullptr);
    // Marks a file missing without pruning any knowledge. Clearing the mark
    // happens when the file is seen again (upsertFile) or explicitly here.
    bool markMissing(const QString &fileId, bool missing, QString *error = nullptr);
    // A content hash is a relink hint only; it never enforces uniqueness.
    bool setContentHash(const QString &fileId, const QString &sha256, QString *error = nullptr);
    bool setRating(const QString &fileId, int rating, QString *error = nullptr);

    // Tags. colorSlot < 0 picks the stable default slot for the case-folded
    // name; an explicit 0-7 overrides the stored slot. Tag names are unique
    // case-folded, and tag definitions are shared across files.
    bool setTag(const QString &fileId, const QString &tag, int colorSlot = -1,
                QString *error = nullptr);
    bool removeTag(const QString &fileId, const QString &tag, QString *error = nullptr);
    bool setTagColor(const QString &tagId, int colorSlot, QString *error = nullptr);
    QVariantList tags(QString *error = nullptr) const;

    // Typed custom properties. defineProperty() upserts by machine key;
    // options for enums are QVariantMaps of {value, label, slot}. Changing a
    // type while values exist is refused. An invalid QVariant clears a value.
    bool defineProperty(const QString &key, const QString &label, const QString &type,
                        const QVariantList &options = QVariantList(),
                        QString *error = nullptr);
    bool removeProperty(const QString &key, QString *error = nullptr);
    bool setValue(const QString &fileId, const QString &propertyKey, const QVariant &value,
                  QString *error = nullptr);

    // {known, fileId, path, rating, missing, tags:[{tag_id,name,color_slot}],
    //  tag_names:[name], values:{key:value}, pageCount}
    QVariantMap knowledgeForPath(const QString &path, QString *error = nullptr);

    // One Page per file in v1. savePage() upserts the single row; the page_id
    // is the file_id, and sort_order is kept for a later multi-page extension.
    bool savePage(const QString &fileId, const QString &markdown, QString *error = nullptr);
    QString pageForFile(const QString &fileId, QString *error = nullptr) const;
    // {markdown, updated_ms, exists}. updated_ms is the page's version for
    // conflict detection: 0 when no page row exists yet.
    QVariantMap pageRecordForFile(const QString &fileId, QString *error = nullptr) const;
    // Read-only lookup by normalized path key: never inserts a files row.
    QVariantMap pageRecordForPath(const QString &path, QString *error = nullptr) const;

    // Conditional page write (R23a). The version check and the write share one
    // IMMEDIATE transaction, so no other writer can land between them.
    // expectedUpdatedMs < 0 writes unconditionally; 0 means "no page yet".
    // On Conflict, currentMarkdown/currentUpdatedMs hold the stored page.
    enum class PageSaveStatus { Saved, Conflict, Failed };
    struct PageSaveResult {
        PageSaveStatus status = PageSaveStatus::Failed;
        qint64 updatedMs = 0;
        QString currentMarkdown;
    };
    PageSaveResult savePageIfVersion(const QString &fileId, const QString &markdown,
                                     qint64 expectedUpdatedMs, QString *error = nullptr);

    // Saved views store a validated filter AST (never SQL) plus presentation
    // JSON. saveView() upserts by view_id, generating one when absent.
    bool saveView(const QVariantMap &view, QString *error = nullptr);
    QVariantList savedViews(QString *error = nullptr) const;
    QVariantList propertyDefinitions(QString *error = nullptr) const;
    bool removeView(const QString &viewId, QString *error = nullptr);

    // Consistent online copy via SQLite's VACUUM INTO: includes committed WAL
    // content, never copies -wal/-shm by hand and needs no exclusive lock, so
    // it is safe while the app is running. The destination's parent directory
    // is created; an existing file is an error.
    bool backupTo(const QString &destination, QString *error = nullptr);

    // Compiles the fixed filter AST to parameterized SQL and returns
    // {rows: QVariantList, total: int, error: QString}. Rows carry file_id, path, path_key,
    // name, rating, tags, tag_names, values, page_count, missing, MIME/size
    // metadata, and every property value under its key. Invalid fields,
    // operators or values fail with an error instead of widening the query.
    QVariantMap query(const QVariantMap &ast, int limit, int offset, QString *error = nullptr);

    // Absolute, canonical when the file exists, cleaned, without a trailing
    // slash. Equivalent spellings of one file share an identity.
    static QString normalizePathKey(const QString &path);
    // Stable hash of the case-folded name modulo 8. Never qHash(): its seed is
    // process-random and the slot must survive restarts.
    static int defaultTagColorSlot(const QString &tag);
    // True for SQLITE_BUSY/SQLITE_LOCKED failures, which a caller may retry.
    static bool isRetryableError(const QString &error);

private:
    struct PropertyInfo
    {
        QString propertyId;
        QString valueType;
        QVariantList options;
    };

    bool ready(QString *error) const;
    bool checkThread(QString *error) const;
    bool exec(const QString &sql, const QVariantList &binds, QString *error) const;
    bool run(QSqlQuery &query, const QString &sql, const QVariantList &binds,
             QString *error) const;
    bool beginTransaction(QString *error);
    bool commitTransaction(QString *error);
    void rollbackTransaction();
    void setError(QString *error, const QString &message) const;

    static QVariantList fileMetadata(const QString &displayPath);
    bool ensureFileRow(const QString &pathKey, const QString &displayPath, QString *fileId,
                       QString *error);
    bool propertyInfo(const QString &key, PropertyInfo *info, QString *error) const;
    QString tagIdForNameKey(const QString &nameKey, int *colorSlot, QString *error) const;
    bool appendFileDetails(const QString &fileId, QVariantMap *row, QString *error) const;
    bool compileQueryNode(const QVariantMap &node, int depth, QString *sql,
                          QVariantList *binds, QString *error) const;
    bool compilePropertyClause(const QVariantMap &node, QString *sql, QVariantList *binds,
                               QString *error) const;

    QString m_dbPath;
    QString m_connectionName;
    mutable QString m_lastError;
    QSqlDatabase m_db;
    QThread *m_ownerThread = nullptr;
};

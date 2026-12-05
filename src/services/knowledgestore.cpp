#include "knowledgestore.h"

#include <algorithm>

#include <QDate>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QHash>
#include <QMimeDatabase>
#include <QRegularExpression>
#include <QSqlError>
#include <QSqlQuery>
#include <QThread>
#include <QUrl>
#include <QUuid>

namespace {

constexpr int kBusyTimeoutMs = 1000;
constexpr int kMaxQueryDepth = 8;

QString newId()
{
    return QUuid::createUuid().toString(QUuid::WithoutBraces);
}

qint64 nowMs()
{
    return QDateTime::currentMSecsSinceEpoch();
}

QString describeSqlError(const QSqlError &error)
{
    const QString text = error.text();
    const QString code = error.nativeErrorCode();
    if (code == QStringLiteral("5") || code == QStringLiteral("6")
        || text.contains(QStringLiteral("locked"), Qt::CaseInsensitive)
        || text.contains(QStringLiteral("busy"), Qt::CaseInsensitive)) {
        return QStringLiteral("database is busy: %1").arg(text);
    }
    return text;
}

QString displayPathFor(const QString &path)
{
    QString value = path;
    if (value.startsWith(QStringLiteral("file:"), Qt::CaseInsensitive)) {
        const QUrl url(value);
        if (url.isLocalFile())
            value = url.toLocalFile();
    }
    if (value.isEmpty())
        return {};
    return QDir::cleanPath(QFileInfo(value).absoluteFilePath());
}

bool strictDouble(const QVariant &value, double *out)
{
    switch (value.metaType().id()) {
    case QMetaType::Int:
    case QMetaType::UInt:
    case QMetaType::LongLong:
    case QMetaType::ULongLong:
    case QMetaType::Double:
    case QMetaType::Float:
        *out = value.toDouble();
        return true;
    case QMetaType::QString: {
        bool ok = false;
        const double number = value.toString().trimmed().toDouble(&ok);
        if (ok)
            *out = number;
        return ok;
    }
    default:
        return false;
    }
}

bool strictBool(const QVariant &value, bool *out)
{
    switch (value.metaType().id()) {
    case QMetaType::Bool:
        *out = value.toBool();
        return true;
    case QMetaType::Int:
    case QMetaType::UInt:
    case QMetaType::LongLong:
    case QMetaType::ULongLong: {
        const qlonglong number = value.toLongLong();
        if (number == 0 || number == 1) {
            *out = number == 1;
            return true;
        }
        return false;
    }
    default:
        return false;
    }
}

QString strictIsoDate(const QVariant &value)
{
    switch (value.metaType().id()) {
    case QMetaType::QDate: {
        const QDate date = value.toDate();
        return date.isValid() ? date.toString(Qt::ISODate) : QString();
    }
    case QMetaType::QDateTime: {
        const QDateTime dateTime = value.toDateTime();
        return dateTime.isValid() ? dateTime.date().toString(Qt::ISODate) : QString();
    }
    case QMetaType::QString: {
        const QDate date = QDate::fromString(value.toString().trimmed(), Qt::ISODate);
        return date.isValid() ? date.toString(Qt::ISODate) : QString();
    }
    default:
        return {};
    }
}

QStringList placeholders(int count)
{
    QStringList values;
    for (int i = 0; i < count; ++i)
        values.append(QStringLiteral("?"));
    return values;
}

QStringList schemaStatementsV1()
{
    return {
        QStringLiteral(R"(CREATE TABLE files (
            file_id TEXT PRIMARY KEY,
            path_key TEXT NOT NULL UNIQUE,
            path TEXT NOT NULL,
            content_sha256 TEXT,
            size_bytes INTEGER,
            mtime_ms INTEGER,
            mime_type TEXT,
            rating INTEGER CHECK (rating BETWEEN 0 AND 5),
            missing_since_ms INTEGER,
            created_ms INTEGER NOT NULL,
            updated_ms INTEGER NOT NULL
        ))"),
        QStringLiteral("CREATE INDEX files_content_hash ON files(content_sha256) "
                       "WHERE content_sha256 IS NOT NULL"),
        QStringLiteral(R"(CREATE TABLE property_definitions (
            property_id TEXT PRIMARY KEY,
            key TEXT NOT NULL UNIQUE,
            label TEXT NOT NULL,
            value_type TEXT NOT NULL CHECK (value_type IN ('text','number','boolean','date','enum')),
            options_json TEXT NOT NULL DEFAULT '[]',
            scope_key TEXT NOT NULL DEFAULT '',
            searchable INTEGER NOT NULL DEFAULT 1,
            created_ms INTEGER NOT NULL,
            updated_ms INTEGER NOT NULL
        ))"),
        QStringLiteral(R"(CREATE TABLE file_values (
            file_id TEXT NOT NULL REFERENCES files(file_id) ON DELETE CASCADE,
            property_id TEXT NOT NULL REFERENCES property_definitions(property_id) ON DELETE CASCADE,
            value_text TEXT,
            value_number REAL,
            value_boolean INTEGER CHECK (value_boolean IN (0,1)),
            value_date TEXT,
            updated_ms INTEGER NOT NULL,
            PRIMARY KEY(file_id, property_id),
            CHECK ((value_text IS NOT NULL) + (value_number IS NOT NULL) +
                   (value_boolean IS NOT NULL) + (value_date IS NOT NULL) = 1)
        ))"),
        QStringLiteral("CREATE INDEX file_values_text ON file_values(property_id, value_text)"),
        QStringLiteral("CREATE INDEX file_values_number ON file_values(property_id, value_number)"),
        QStringLiteral("CREATE INDEX file_values_date ON file_values(property_id, value_date)"),
        QStringLiteral(R"(CREATE TABLE tags (
            tag_id TEXT PRIMARY KEY,
            name TEXT NOT NULL,
            name_key TEXT NOT NULL UNIQUE,
            color_slot INTEGER NOT NULL DEFAULT 0 CHECK (color_slot BETWEEN 0 AND 7),
            created_ms INTEGER NOT NULL
        ))"),
        QStringLiteral(R"(CREATE TABLE file_tags (
            file_id TEXT NOT NULL REFERENCES files(file_id) ON DELETE CASCADE,
            tag_id TEXT NOT NULL REFERENCES tags(tag_id) ON DELETE CASCADE,
            created_ms INTEGER NOT NULL,
            PRIMARY KEY(file_id, tag_id)
        ))"),
        QStringLiteral("CREATE INDEX file_tags_tag_file ON file_tags(tag_id, file_id)"),
        QStringLiteral(R"(CREATE TABLE pages (
            page_id TEXT PRIMARY KEY,
            file_id TEXT NOT NULL REFERENCES files(file_id) ON DELETE CASCADE,
            title TEXT NOT NULL,
            body_markdown TEXT NOT NULL DEFAULT '',
            sort_order INTEGER NOT NULL DEFAULT 0,
            created_ms INTEGER NOT NULL,
            updated_ms INTEGER NOT NULL
        ))"),
        QStringLiteral("CREATE INDEX pages_file_order ON pages(file_id, sort_order, updated_ms)"),
        QStringLiteral(R"(CREATE TABLE saved_views (
            view_id TEXT PRIMARY KEY,
            name TEXT NOT NULL,
            view_type TEXT NOT NULL CHECK (view_type IN ('list','board','calendar','gallery')),
            query_json TEXT NOT NULL,
            presentation_json TEXT NOT NULL DEFAULT '{}',
            sort_order INTEGER NOT NULL DEFAULT 0,
            created_ms INTEGER NOT NULL,
            updated_ms INTEGER NOT NULL
        ))"),
    };
}

} // namespace

KnowledgeStore::KnowledgeStore(const QString &dbPath, QObject *parent)
    : QObject(parent)
    , m_dbPath(dbPath)
    , m_connectionName(QStringLiteral("hyprfm-knowledge-%1").arg(newId()))
    , m_ownerThread(QThread::currentThread())
{
}

KnowledgeStore::~KnowledgeStore()
{
    close();
}

void KnowledgeStore::close()
{
    if (m_db.isValid() && m_db.isOpen())
        m_db.close();
    m_db = QSqlDatabase();
    if (QSqlDatabase::contains(m_connectionName))
        QSqlDatabase::removeDatabase(m_connectionName);
}

bool KnowledgeStore::isOpen() const
{
    return m_db.isValid() && m_db.isOpen();
}

QString KnowledgeStore::databasePath() const
{
    return m_dbPath;
}

QString KnowledgeStore::connectionName() const
{
    return m_connectionName;
}

QString KnowledgeStore::lastError() const
{
    return m_lastError;
}

void KnowledgeStore::setError(QString *error, const QString &message) const
{
    m_lastError = message;
    if (error)
        *error = message;
}

bool KnowledgeStore::checkThread(QString *error) const
{
    if (QThread::currentThread() == m_ownerThread)
        return true;
    setError(error, QStringLiteral("knowledge store must be used from the thread that created it"));
    return false;
}

bool KnowledgeStore::ready(QString *error) const
{
    if (!checkThread(error))
        return false;
    if (!isOpen()) {
        setError(error, QStringLiteral("knowledge database is not open"));
        return false;
    }
    return true;
}

bool KnowledgeStore::open(QString *error)
{
    setError(error, QString());
    if (!checkThread(error))
        return false;
    if (isOpen())
        return migrate(error);
    if (m_dbPath.isEmpty()) {
        setError(error, QStringLiteral("knowledge database path is empty"));
        return false;
    }
    if (!QSqlDatabase::isDriverAvailable(QStringLiteral("QSQLITE"))) {
        setError(error, QStringLiteral("the SQLite driver (QSQLITE) is not available"));
        return false;
    }

    if (m_dbPath != QStringLiteral(":memory:")) {
        const QFileInfo info(m_dbPath);
        const QDir parent = info.absoluteDir();
        if (!parent.exists()) {
            if (!QDir().mkpath(parent.absolutePath())) {
                setError(error, QStringLiteral("cannot create the knowledge database directory '%1'")
                                    .arg(parent.absolutePath()));
                return false;
            }
            QFile::setPermissions(parent.absolutePath(),
                                  QFileDevice::ReadOwner | QFileDevice::WriteOwner
                                      | QFileDevice::ExeOwner);
        }
    }

    m_db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), m_connectionName);
    m_db.setDatabaseName(m_dbPath);
    if (!m_db.open()) {
        setError(error, describeSqlError(m_db.lastError()));
        close();
        return false;
    }

    if (m_dbPath != QStringLiteral(":memory:")) {
        // Pages and properties can hold private notes; keep the database file
        // owner-only even if the surrounding directory is more permissive.
        QFile::setPermissions(m_dbPath, QFileDevice::ReadOwner | QFileDevice::WriteOwner);
    }

    if (!exec(QStringLiteral("PRAGMA foreign_keys = ON"), {}, error)
        || !exec(QStringLiteral("PRAGMA busy_timeout = %1").arg(kBusyTimeoutMs), {}, error)
        || !exec(QStringLiteral("PRAGMA journal_mode = WAL"), {}, error)) {
        close();
        return false;
    }
    // With WAL this is durable across application crashes and much cheaper
    // than FULL; the knowledge store is not a ledger.
    if (!exec(QStringLiteral("PRAGMA synchronous = NORMAL"), {}, error)) {
        close();
        return false;
    }

    if (!migrate(error)) {
        close();
        return false;
    }
    return true;
}

int KnowledgeStore::userVersion() const
{
    if (!checkThread(nullptr) || !isOpen())
        return -1;
    QSqlQuery query(m_db);
    if (!query.exec(QStringLiteral("PRAGMA user_version")) || !query.next())
        return -1;
    return query.value(0).toInt();
}

bool KnowledgeStore::migrate(QString *error)
{
    setError(error, QString());
    if (!ready(error))
        return false;

    const int version = userVersion();
    if (version < 0) {
        setError(error, QStringLiteral("cannot read the knowledge schema version"));
        return false;
    }
    if (version > kSchemaVersion) {
        setError(error, QStringLiteral("knowledge database schema version %1 is newer than the "
                                       "supported version %2")
                            .arg(version)
                            .arg(kSchemaVersion));
        return false;
    }
    if (version == kSchemaVersion)
        return true;

    if (!beginTransaction(error))
        return false;

    int current = version;
    while (current < kSchemaVersion) {
        const int next = current + 1;
        QStringList statements;
        if (next == 1)
            statements = schemaStatementsV1();

        if (statements.isEmpty()) {
            setError(error, QStringLiteral("no migration is defined from schema version %1")
                                .arg(current));
            rollbackTransaction();
            return false;
        }

        for (const QString &sql : statements) {
            if (!exec(sql, {}, error)) {
                rollbackTransaction();
                return false;
            }
        }
        // The version is written inside the same transaction as the DDL, so a
        // failed step leaves both the schema and the version untouched.
        if (!exec(QStringLiteral("PRAGMA user_version = %1").arg(next), {}, error)) {
            rollbackTransaction();
            return false;
        }
        current = next;
    }

    if (!commitTransaction(error)) {
        rollbackTransaction();
        return false;
    }
    return true;
}

bool KnowledgeStore::beginTransaction(QString *error)
{
    return exec(QStringLiteral("BEGIN IMMEDIATE"), {}, error);
}

bool KnowledgeStore::commitTransaction(QString *error)
{
    return exec(QStringLiteral("COMMIT"), {}, error);
}

void KnowledgeStore::rollbackTransaction()
{
    QSqlQuery query(m_db);
    query.exec(QStringLiteral("ROLLBACK"));
}

bool KnowledgeStore::exec(const QString &sql, const QVariantList &binds, QString *error) const
{
    QSqlQuery query(m_db);
    return run(query, sql, binds, error);
}

bool KnowledgeStore::run(QSqlQuery &query, const QString &sql, const QVariantList &binds,
                         QString *error) const
{
    if (!query.prepare(sql)) {
        setError(error, describeSqlError(query.lastError()));
        return false;
    }
    for (const QVariant &bind : binds)
        query.addBindValue(bind);
    if (!query.exec()) {
        setError(error, describeSqlError(query.lastError()));
        return false;
    }
    return true;
}

QString KnowledgeStore::normalizePathKey(const QString &path)
{
    QString value = path;
    if (value.startsWith(QStringLiteral("file:"), Qt::CaseInsensitive)) {
        const QUrl url(value);
        if (url.isLocalFile())
            value = url.toLocalFile();
    }
    if (value.isEmpty())
        return {};

    const QFileInfo info(value);
    QString absolute = info.isAbsolute() ? info.absoluteFilePath()
                                         : QDir::current().absoluteFilePath(value);
    absolute = QDir::cleanPath(absolute);
    while (absolute.size() > 1 && absolute.endsWith(QLatin1Char('/')))
        absolute.chop(1);

    // Canonical resolution removes symlink aliases and "." / ".." spellings
    // when the file exists. A missing file falls back to the cleaned absolute
    // spelling so a forgotten file can still be recognised as itself.
    const QString canonical = QFileInfo(absolute).canonicalFilePath();
    if (!canonical.isEmpty()) {
        QString cleaned = QDir::cleanPath(canonical);
        while (cleaned.size() > 1 && cleaned.endsWith(QLatin1Char('/')))
            cleaned.chop(1);
        return cleaned;
    }
    return absolute;
}

int KnowledgeStore::defaultTagColorSlot(const QString &tag)
{
    // FNV-1a over the case-folded UTF-8 bytes. qHash() is salted per process,
    // so it cannot produce a slot that survives a restart.
    const QByteArray bytes = tag.trimmed().toCaseFolded().toUtf8();
    quint64 hash = 14695981039346656037ULL;
    for (const char byte : bytes) {
        hash ^= static_cast<quint8>(byte);
        hash *= 1099511628211ULL;
    }
    return static_cast<int>(hash % 8);
}

bool KnowledgeStore::isRetryableError(const QString &error)
{
    const QString lower = error.toLower();
    return lower.contains(QStringLiteral("busy")) || lower.contains(QStringLiteral("locked"));
}

// {size_bytes, mtime_ms, mime_type} for an existing local regular file, else empty.
QVariantList KnowledgeStore::fileMetadata(const QString &displayPath)
{
    const QFileInfo info(displayPath);
    if (displayPath.isEmpty() || !info.exists() || !info.isFile())
        return {};
    static thread_local QMimeDatabase mimeDb;
    const QString mime = mimeDb.mimeTypeForFile(info).name();
    return {info.size(), info.lastModified().toMSecsSinceEpoch(),
            mime.isEmpty() ? QVariant() : QVariant(mime)};
}

bool KnowledgeStore::ensureFileRow(const QString &pathKey, const QString &displayPath,
                                   QString *fileId, QString *error)
{
    QSqlQuery existing(m_db);
    if (!run(existing, QStringLiteral("SELECT file_id, mtime_ms FROM files WHERE path_key = ?"), {pathKey},
             error)) {
        return false;
    }
    if (existing.next()) {
        *fileId = existing.value(0).toString();
        // Rows created before metadata capture have NULL mtime/mime; fill them
        // the first time the file is touched again (never a crawl).
        if (existing.value(1).isNull()) {
            const QVariantList meta = fileMetadata(displayPath);
            if (!meta.isEmpty()) {
                QSqlQuery fill(m_db);
                QString ignored;
                run(fill,
                    QStringLiteral("UPDATE files SET size_bytes = ?, mtime_ms = ?, mime_type = ? "
                                   "WHERE file_id = ? AND mtime_ms IS NULL"),
                    {meta.at(0), meta.at(1), meta.at(2), *fileId}, &ignored);
            }
        }
        return true;
    }

    const QString id = newId();
    const qint64 now = nowMs();
    // size, mtime and mime for the gallery, board icons and the calendar's
    // Modified source. Runs on the store's worker thread; one stat plus a
    // mime sniff of this one file, only when its row is first created.
    QVariantList meta = fileMetadata(displayPath);
    if (meta.isEmpty())
        meta = {QVariant(), QVariant(), QVariant()};
    QSqlQuery insert(m_db);
    if (!run(insert,
             QStringLiteral("INSERT INTO files (file_id, path_key, path, rating, size_bytes, "
                            "mtime_ms, mime_type, created_ms, updated_ms) "
                            "VALUES (?, ?, ?, 0, ?, ?, ?, ?, ?)"),
             {id, pathKey, displayPath, meta.at(0), meta.at(1), meta.at(2), now, now}, error)) {
        // Another connection may have registered the same path between the
        // SELECT and the INSERT; re-read instead of failing a harmless race.
        QSqlQuery retry(m_db);
        QString retryError;
        if (run(retry, QStringLiteral("SELECT file_id FROM files WHERE path_key = ?"), {pathKey},
                &retryError)
            && retry.next()) {
            *fileId = retry.value(0).toString();
            setError(error, QString());
            return true;
        }
        return false;
    }
    *fileId = id;
    return true;
}

QString KnowledgeStore::fileIdForPath(const QString &path, QString *error)
{
    setError(error, QString());
    if (!ready(error))
        return {};
    const QString pathKey = normalizePathKey(path);
    if (pathKey.isEmpty()) {
        setError(error, QStringLiteral("cannot use an empty path as a file identity"));
        return {};
    }
    QString id;
    if (!ensureFileRow(pathKey, displayPathFor(path), &id, error))
        return {};
    return id;
}

bool KnowledgeStore::upsertFile(const QString &path, qint64 size, qint64 mtimeMs,
                                const QString &mime, QString *error)
{
    setError(error, QString());
    if (!ready(error))
        return false;
    const QString pathKey = normalizePathKey(path);
    if (pathKey.isEmpty()) {
        setError(error, QStringLiteral("cannot use an empty path as a file identity"));
        return false;
    }

    const QString displayPath = displayPathFor(path);
    QString id;
    if (!ensureFileRow(pathKey, displayPath, &id, error))
        return false;

    QSqlQuery update(m_db);
    const QVariant mimeValue = mime.isEmpty() ? QVariant() : QVariant(mime);
    return run(update,
               QStringLiteral("UPDATE files SET path = ?, size_bytes = ?, mtime_ms = ?, "
                              "mime_type = ?, missing_since_ms = NULL, updated_ms = ? "
                              "WHERE file_id = ?"),
               {displayPath, size, mtimeMs, mimeValue, nowMs(), id}, error);
}

bool KnowledgeStore::relinkFile(const QString &oldPath, const QString &newPath, QString *error)
{
    setError(error, QString());
    if (!ready(error))
        return false;
    const QString oldKey = normalizePathKey(oldPath);
    const QString newKey = normalizePathKey(newPath);
    if (oldKey.isEmpty() || newKey.isEmpty()) {
        setError(error, QStringLiteral("relink needs two non-empty paths"));
        return false;
    }
    if (oldKey == newKey)
        return true;

    QSqlQuery source(m_db);
    if (!run(source, QStringLiteral("SELECT file_id FROM files WHERE path_key = ?"), {oldKey},
             error)) {
        return false;
    }
    if (!source.next()) {
        setError(error, QStringLiteral("no knowledge entry exists for the source path"));
        return false;
    }
    const QString fileId = source.value(0).toString();

    QSqlQuery target(m_db);
    if (!run(target, QStringLiteral("SELECT file_id FROM files WHERE path_key = ?"), {newKey},
             error)) {
        return false;
    }
    if (target.next() && target.value(0).toString() != fileId) {
        setError(error, QStringLiteral("the destination path is already registered as a "
                                       "different file; refusing to merge"));
        return false;
    }

    if (!beginTransaction(error))
        return false;
    QSqlQuery update(m_db);
    if (!run(update,
             QStringLiteral("UPDATE files SET path_key = ?, path = ?, missing_since_ms = NULL, "
                            "updated_ms = ? WHERE file_id = ?"),
             {newKey, displayPathFor(newPath), nowMs(), fileId}, error)) {
        rollbackTransaction();
        return false;
    }
    if (!commitTransaction(error)) {
        rollbackTransaction();
        return false;
    }
    return true;
}

bool KnowledgeStore::markMissing(const QString &fileId, bool missing, QString *error)
{
    setError(error, QString());
    if (!ready(error))
        return false;
    QSqlQuery update(m_db);
    if (!run(update,
             QStringLiteral("UPDATE files SET missing_since_ms = ?, updated_ms = ? "
                            "WHERE file_id = ?"),
             {missing ? QVariant(nowMs()) : QVariant(), nowMs(), fileId}, error)) {
        return false;
    }
    if (update.numRowsAffected() == 0) {
        setError(error, QStringLiteral("no file exists with that identity"));
        return false;
    }
    return true;
}

bool KnowledgeStore::setContentHash(const QString &fileId, const QString &sha256, QString *error)
{
    setError(error, QString());
    if (!ready(error))
        return false;
    QSqlQuery update(m_db);
    if (!run(update,
             QStringLiteral("UPDATE files SET content_sha256 = ?, updated_ms = ? "
                            "WHERE file_id = ?"),
             {sha256.isEmpty() ? QVariant() : QVariant(sha256), nowMs(), fileId}, error)) {
        return false;
    }
    if (update.numRowsAffected() == 0) {
        setError(error, QStringLiteral("no file exists with that identity"));
        return false;
    }
    return true;
}

bool KnowledgeStore::setRating(const QString &fileId, int rating, QString *error)
{
    setError(error, QString());
    if (!ready(error))
        return false;
    if (rating < 0 || rating > 5) {
        setError(error, QStringLiteral("rating must be between 0 and 5"));
        return false;
    }
    QSqlQuery update(m_db);
    if (!run(update, QStringLiteral("UPDATE files SET rating = ?, updated_ms = ? "
                                    "WHERE file_id = ?"),
             {rating, nowMs(), fileId}, error)) {
        return false;
    }
    if (update.numRowsAffected() == 0) {
        setError(error, QStringLiteral("no file exists with that identity"));
        return false;
    }
    return true;
}

QString KnowledgeStore::tagIdForNameKey(const QString &nameKey, int *colorSlot,
                                        QString *error) const
{
    QSqlQuery query(m_db);
    if (!run(query, QStringLiteral("SELECT tag_id, color_slot FROM tags WHERE name_key = ?"),
             {nameKey}, error)) {
        return {};
    }
    if (query.next()) {
        if (colorSlot)
            *colorSlot = query.value(1).toInt();
        return query.value(0).toString();
    }
    if (colorSlot)
        *colorSlot = -1;
    return {};
}

bool KnowledgeStore::setTag(const QString &fileId, const QString &tag, int colorSlot,
                            QString *error)
{
    setError(error, QString());
    if (!ready(error))
        return false;
    const QString name = tag.trimmed();
    if (name.isEmpty()) {
        setError(error, QStringLiteral("tag name must not be empty"));
        return false;
    }
    if (colorSlot > 7) {
        setError(error, QStringLiteral("tag color slot must be between 0 and 7"));
        return false;
    }
    const QString nameKey = name.toCaseFolded();

    if (!beginTransaction(error))
        return false;

    int existingSlot = -1;
    QString tagId = tagIdForNameKey(nameKey, &existingSlot, error);
    if (tagId.isEmpty() && !m_lastError.isEmpty()) {
        rollbackTransaction();
        return false;
    }

    const int slot = colorSlot >= 0 ? colorSlot : defaultTagColorSlot(name);
    if (tagId.isEmpty()) {
        tagId = newId();
        QSqlQuery insert(m_db);
        if (!run(insert,
                 QStringLiteral("INSERT INTO tags (tag_id, name, name_key, color_slot, "
                                "created_ms) VALUES (?, ?, ?, ?, ?)"),
                 {tagId, name, nameKey, slot, nowMs()}, error)) {
            rollbackTransaction();
            return false;
        }
    } else if (colorSlot >= 0 && existingSlot != colorSlot) {
        QSqlQuery update(m_db);
        if (!run(update, QStringLiteral("UPDATE tags SET color_slot = ? WHERE tag_id = ?"),
                 {colorSlot, tagId}, error)) {
            rollbackTransaction();
            return false;
        }
    }

    QSqlQuery link(m_db);
    if (!run(link,
             QStringLiteral("INSERT OR IGNORE INTO file_tags (file_id, tag_id, created_ms) "
                            "VALUES (?, ?, ?)"),
             {fileId, tagId, nowMs()}, error)) {
        rollbackTransaction();
        return false;
    }
    if (!commitTransaction(error)) {
        rollbackTransaction();
        return false;
    }
    return true;
}

bool KnowledgeStore::removeTag(const QString &fileId, const QString &tag, QString *error)
{
    setError(error, QString());
    if (!ready(error))
        return false;
    const QString name = tag.trimmed();
    if (name.isEmpty()) {
        setError(error, QStringLiteral("tag name must not be empty"));
        return false;
    }
    QSqlQuery remove(m_db);
    return run(remove,
               QStringLiteral("DELETE FROM file_tags WHERE file_id = ? AND tag_id IN "
                              "(SELECT tag_id FROM tags WHERE name_key = ?)"),
               {fileId, name.toCaseFolded()}, error);
}

bool KnowledgeStore::setTagColor(const QString &tagId, int colorSlot, QString *error)
{
    setError(error, QString());
    if (!ready(error))
        return false;
    if (colorSlot < 0 || colorSlot > 7) {
        setError(error, QStringLiteral("tag color slot must be between 0 and 7"));
        return false;
    }
    QSqlQuery update(m_db);
    if (!run(update, QStringLiteral("UPDATE tags SET color_slot = ? WHERE tag_id = ?"),
             {colorSlot, tagId}, error)) {
        return false;
    }
    if (update.numRowsAffected() == 0) {
        setError(error, QStringLiteral("no tag exists with that identity"));
        return false;
    }
    return true;
}

QVariantList KnowledgeStore::tags(QString *error) const
{
    setError(error, QString());
    QVariantList result;
    if (!ready(error))
        return result;

    QSqlQuery query(m_db);
    if (!run(query,
             QStringLiteral("SELECT t.tag_id, t.name, t.color_slot, COUNT(ft.file_id) "
                            "FROM tags t LEFT JOIN file_tags ft ON ft.tag_id = t.tag_id "
                            "GROUP BY t.tag_id, t.name, t.color_slot, t.name_key "
                            "ORDER BY t.name_key"),
             {}, error)) {
        return result;
    }

    while (query.next()) {
        result.append(QVariantMap{
            {QStringLiteral("tag_id"), query.value(0).toString()},
            {QStringLiteral("name"), query.value(1).toString()},
            {QStringLiteral("color_slot"), query.value(2).toInt()},
            {QStringLiteral("usage"), query.value(3).toInt()},
        });
    }
    return result;
}

bool KnowledgeStore::defineProperty(const QString &key, const QString &label,
                                    const QString &type, const QVariantList &options,
                                    QString *error)
{
    setError(error, QString());
    if (!ready(error))
        return false;

    const QString propertyKey = key.trimmed();
    static const QRegularExpression keyPattern(QStringLiteral("^[A-Za-z0-9_.-]{1,64}$"));
    if (!keyPattern.match(propertyKey).hasMatch()) {
        setError(error, QStringLiteral("property key must be 1-64 letters, digits, '_', '.' "
                                       "or '-'"));
        return false;
    }
    static const QStringList types = {QStringLiteral("text"), QStringLiteral("number"),
                                      QStringLiteral("boolean"), QStringLiteral("date"),
                                      QStringLiteral("enum")};
    if (!types.contains(type)) {
        setError(error, QStringLiteral("unsupported property type '%1'").arg(type));
        return false;
    }

    QVariantList normalizedOptions;
    if (type == QStringLiteral("enum")) {
        if (options.isEmpty()) {
            setError(error, QStringLiteral("an enum property needs at least one option"));
            return false;
        }
        QStringList seenValues;
        for (const QVariant &raw : options) {
            const QVariantMap option = raw.toMap();
            const QString value = option.value(QStringLiteral("value")).toString().trimmed();
            if (value.isEmpty()) {
                setError(error, QStringLiteral("every enum option needs a value"));
                return false;
            }
            if (seenValues.contains(value)) {
                setError(error, QStringLiteral("duplicate enum option value '%1'").arg(value));
                return false;
            }
            seenValues.append(value);
            const QString optionLabel =
                option.value(QStringLiteral("label")).toString().trimmed().isEmpty()
                    ? value
                    : option.value(QStringLiteral("label")).toString().trimmed();
            int slot = option.value(QStringLiteral("slot"), -1).toInt();
            if (slot < 0)
                slot = defaultTagColorSlot(value);
            if (slot > 7) {
                setError(error, QStringLiteral("enum option slots must be between 0 and 7"));
                return false;
            }
            normalizedOptions.append(QVariantMap({{QStringLiteral("value"), value},
                                                  {QStringLiteral("label"), optionLabel},
                                                  {QStringLiteral("slot"), slot}}));
        }
    }

    QJsonArray optionsArray;
    for (const QVariant &option : normalizedOptions)
        optionsArray.append(QJsonObject::fromVariantMap(option.toMap()));
    const QString optionsJson =
        QString::fromUtf8(QJsonDocument(optionsArray).toJson(QJsonDocument::Compact));
    const QString propertyLabel = label.trimmed().isEmpty() ? propertyKey : label.trimmed();
    const qint64 now = nowMs();

    if (!beginTransaction(error))
        return false;

    QSqlQuery existing(m_db);
    if (!run(existing, QStringLiteral("SELECT property_id, value_type FROM property_definitions "
                                      "WHERE key = ?"),
             {propertyKey}, error)) {
        rollbackTransaction();
        return false;
    }

    if (existing.next()) {
        const QString propertyId = existing.value(0).toString();
        const QString existingType = existing.value(1).toString();
        if (existingType != type) {
            QSqlQuery values(m_db);
            if (!run(values, QStringLiteral("SELECT COUNT(*) FROM file_values "
                                            "WHERE property_id = ?"),
                     {propertyId}, error)) {
                rollbackTransaction();
                return false;
            }
            if (values.next() && values.value(0).toInt() > 0) {
                setError(error, QStringLiteral("cannot change the type of property '%1' while "
                                               "values exist")
                                    .arg(propertyKey));
                rollbackTransaction();
                return false;
            }
        }
        QSqlQuery update(m_db);
        if (!run(update,
                 QStringLiteral("UPDATE property_definitions SET label = ?, value_type = ?, "
                                "options_json = ?, updated_ms = ? WHERE property_id = ?"),
                 {propertyLabel, type, optionsJson, now, propertyId}, error)) {
            rollbackTransaction();
            return false;
        }
    } else {
        QSqlQuery insert(m_db);
        if (!run(insert,
                 QStringLiteral("INSERT INTO property_definitions (property_id, key, label, "
                                "value_type, options_json, scope_key, searchable, created_ms, "
                                "updated_ms) VALUES (?, ?, ?, ?, ?, '', 1, ?, ?)"),
                 {newId(), propertyKey, propertyLabel, type, optionsJson, now, now}, error)) {
            rollbackTransaction();
            return false;
        }
    }

    if (!commitTransaction(error)) {
        rollbackTransaction();
        return false;
    }
    return true;
}

bool KnowledgeStore::removeProperty(const QString &key, QString *error)
{
    setError(error, QString());
    if (!ready(error))
        return false;
    QSqlQuery remove(m_db);
    if (!run(remove, QStringLiteral("DELETE FROM property_definitions WHERE key = ?"),
             {key.trimmed()}, error)) {
        return false;
    }
    if (remove.numRowsAffected() == 0) {
        setError(error, QStringLiteral("no property definition exists with that key"));
        return false;
    }
    return true;
}

bool KnowledgeStore::propertyInfo(const QString &key, PropertyInfo *info, QString *error) const
{
    if (key.trimmed().isEmpty()) {
        setError(error, QStringLiteral("property key must not be empty"));
        return false;
    }
    QSqlQuery query(m_db);
    if (!run(query, QStringLiteral("SELECT property_id, value_type, options_json "
                                   "FROM property_definitions WHERE key = ?"),
             {key.trimmed()}, error)) {
        return false;
    }
    if (!query.next()) {
        setError(error, QStringLiteral("unknown property '%1'").arg(key.trimmed()));
        return false;
    }
    info->propertyId = query.value(0).toString();
    info->valueType = query.value(1).toString();
    info->options =
        QJsonDocument::fromJson(query.value(2).toString().toUtf8()).array().toVariantList();
    return true;
}

bool KnowledgeStore::setValue(const QString &fileId, const QString &propertyKey,
                              const QVariant &value, QString *error)
{
    setError(error, QString());
    if (!ready(error))
        return false;

    QSqlQuery file(m_db);
    if (!run(file, QStringLiteral("SELECT 1 FROM files WHERE file_id = ?"), {fileId}, error))
        return false;
    if (!file.next()) {
        setError(error, QStringLiteral("no file exists with that identity"));
        return false;
    }

    PropertyInfo info;
    if (!propertyInfo(propertyKey, &info, error))
        return false;

    if (!value.isValid() || value.isNull()) {
        QSqlQuery remove(m_db);
        return run(remove,
                   QStringLiteral("DELETE FROM file_values WHERE file_id = ? AND property_id = ?"),
                   {fileId, info.propertyId}, error);
    }

    QVariant text;
    QVariant number;
    QVariant boolean;
    QVariant date;

    if (info.valueType == QStringLiteral("text")) {
        if (value.metaType().id() != QMetaType::QString) {
            setError(error, QStringLiteral("property '%1' expects text").arg(propertyKey));
            return false;
        }
        text = value;
    } else if (info.valueType == QStringLiteral("number")) {
        double parsed = 0.0;
        if (!strictDouble(value, &parsed)) {
            setError(error, QStringLiteral("property '%1' expects a number").arg(propertyKey));
            return false;
        }
        number = parsed;
    } else if (info.valueType == QStringLiteral("boolean")) {
        bool parsed = false;
        if (!strictBool(value, &parsed)) {
            setError(error, QStringLiteral("property '%1' expects a boolean").arg(propertyKey));
            return false;
        }
        boolean = parsed ? 1 : 0;
    } else if (info.valueType == QStringLiteral("date")) {
        const QString parsed = strictIsoDate(value);
        if (parsed.isEmpty()) {
            setError(error, QStringLiteral("property '%1' expects an ISO-8601 date")
                                .arg(propertyKey));
            return false;
        }
        date = parsed;
    } else if (info.valueType == QStringLiteral("enum")) {
        const QString candidate = value.toString();
        bool found = false;
        for (const QVariant &raw : info.options) {
            if (raw.toMap().value(QStringLiteral("value")).toString() == candidate) {
                found = true;
                break;
            }
        }
        if (!found) {
            setError(error, QStringLiteral("'%1' is not an option of property '%2'")
                                .arg(candidate, propertyKey));
            return false;
        }
        text = candidate;
    } else {
        setError(error, QStringLiteral("unsupported property type '%1'").arg(info.valueType));
        return false;
    }

    QSqlQuery upsert(m_db);
    return run(upsert,
               QStringLiteral("INSERT INTO file_values (file_id, property_id, value_text, "
                              "value_number, value_boolean, value_date, updated_ms) "
                              "VALUES (?, ?, ?, ?, ?, ?, ?) "
                              "ON CONFLICT(file_id, property_id) DO UPDATE SET "
                              "value_text = excluded.value_text, "
                              "value_number = excluded.value_number, "
                              "value_boolean = excluded.value_boolean, "
                              "value_date = excluded.value_date, "
                              "updated_ms = excluded.updated_ms"),
               {fileId, info.propertyId, text, number, boolean, date, nowMs()}, error);
}

bool KnowledgeStore::appendFileDetails(const QString &fileId, QVariantMap *row,
                                       QString *error) const
{
    QVariantList tags;
    QStringList names;
    QSqlQuery tagQuery(m_db);
    if (!run(tagQuery,
             QStringLiteral("SELECT t.tag_id, t.name, t.color_slot FROM tags t "
                            "JOIN file_tags ft ON ft.tag_id = t.tag_id "
                            "WHERE ft.file_id = ? ORDER BY t.name_key"),
             {fileId}, error)) {
        return false;
    }
    while (tagQuery.next()) {
        const QString name = tagQuery.value(1).toString();
        tags.append(QVariantMap({{QStringLiteral("tag_id"), tagQuery.value(0).toString()},
                                 {QStringLiteral("name"), name},
                                 {QStringLiteral("color_slot"), tagQuery.value(2).toInt()}}));
        names.append(name);
    }

    QVariantMap values;
    QSqlQuery valueQuery(m_db);
    if (!run(valueQuery,
             QStringLiteral("SELECT pd.key, pd.value_type, v.value_text, v.value_number, "
                            "v.value_boolean, v.value_date FROM file_values v "
                            "JOIN property_definitions pd ON pd.property_id = v.property_id "
                            "WHERE v.file_id = ? ORDER BY pd.key"),
             {fileId}, error)) {
        return false;
    }
    while (valueQuery.next()) {
        const QString key = valueQuery.value(0).toString();
        const QString type = valueQuery.value(1).toString();
        QVariant value;
        if (type == QStringLiteral("number"))
            value = valueQuery.value(3).toDouble();
        else if (type == QStringLiteral("boolean"))
            value = valueQuery.value(4).toInt() != 0;
        else if (type == QStringLiteral("date"))
            value = valueQuery.value(5).toString();
        else
            value = valueQuery.value(2).toString();
        values.insert(key, value);
        // Property values are convenient at the top level for query rows, but
        // never let a property key overwrite a reserved field.
        if (!row->contains(key))
            row->insert(key, value);
    }

    QSqlQuery pageQuery(m_db);
    if (!run(pageQuery, QStringLiteral("SELECT COUNT(*) FROM pages WHERE file_id = ?"), {fileId},
             error)) {
        return false;
    }
    const int pageCount = pageQuery.next() ? pageQuery.value(0).toInt() : 0;

    row->insert(QStringLiteral("tags"), tags);
    row->insert(QStringLiteral("tag_names"), names);
    row->insert(QStringLiteral("values"), values);
    row->insert(QStringLiteral("page_count"), pageCount);
    row->insert(QStringLiteral("pageCount"), pageCount);
    return true;
}

QVariantMap KnowledgeStore::knowledgeForPath(const QString &path, QString *error)
{
    setError(error, QString());
    QVariantMap summary = {
        {QStringLiteral("known"), false},
        {QStringLiteral("fileId"), QString()},
        {QStringLiteral("file_id"), QString()},
        {QStringLiteral("path"), displayPathFor(path)},
        {QStringLiteral("pathKey"), normalizePathKey(path)},
        {QStringLiteral("rating"), 0},
        {QStringLiteral("missing"), false},
        {QStringLiteral("tags"), QVariantList()},
        {QStringLiteral("tag_names"), QStringList()},
        {QStringLiteral("values"), QVariantMap()},
        {QStringLiteral("pageCount"), 0},
        {QStringLiteral("page_count"), 0},
    };

    if (!ready(error))
        return summary;
    const QString pathKey = normalizePathKey(path);
    if (pathKey.isEmpty()) {
        setError(error, QStringLiteral("cannot look up knowledge for an empty path"));
        return summary;
    }

    QSqlQuery query(m_db);
    if (!run(query,
             QStringLiteral("SELECT file_id, path, rating, missing_since_ms FROM files "
                            "WHERE path_key = ?"),
             {pathKey}, error)) {
        return summary;
    }
    if (!query.next())
        return summary;

    const QString fileId = query.value(0).toString();
    const QVariant rating = query.value(2);
    summary.insert(QStringLiteral("known"), true);
    summary.insert(QStringLiteral("fileId"), fileId);
    summary.insert(QStringLiteral("file_id"), fileId);
    summary.insert(QStringLiteral("path"), query.value(1).toString());
    summary.insert(QStringLiteral("rating"), rating.isNull() ? 0 : rating.toInt());
    summary.insert(QStringLiteral("missing"), !query.value(3).isNull());

    if (!appendFileDetails(fileId, &summary, error))
        return summary;
    return summary;
}

bool KnowledgeStore::savePage(const QString &fileId, const QString &markdown, QString *error)
{
    setError(error, QString());
    if (!ready(error))
        return false;

    QSqlQuery file(m_db);
    if (!run(file, QStringLiteral("SELECT path FROM files WHERE file_id = ?"), {fileId}, error))
        return false;
    if (!file.next()) {
        setError(error, QStringLiteral("no file exists with that identity"));
        return false;
    }
    QString title = QFileInfo(file.value(0).toString()).fileName();
    if (title.isEmpty())
        title = QStringLiteral("Page");

    const qint64 now = nowMs();
    QSqlQuery upsert(m_db);
    return run(upsert,
               QStringLiteral("INSERT INTO pages (page_id, file_id, title, body_markdown, "
                              "sort_order, created_ms, updated_ms) VALUES (?, ?, ?, ?, 0, ?, ?) "
                              "ON CONFLICT(page_id) DO UPDATE SET "
                              "body_markdown = excluded.body_markdown, "
                              "updated_ms = excluded.updated_ms"),
               {fileId, fileId, title, markdown, now, now}, error);
}

QString KnowledgeStore::pageForFile(const QString &fileId, QString *error) const
{
    setError(error, QString());
    if (!ready(error))
        return {};
    QSqlQuery query(m_db);
    if (!run(query, QStringLiteral("SELECT body_markdown FROM pages WHERE file_id = ?"),
             {fileId}, error)) {
        return {};
    }
    if (!query.next())
        return {};
    return query.value(0).toString();
}

QVariantMap KnowledgeStore::pageRecordForFile(const QString &fileId, QString *error) const
{
    setError(error, QString());
    QVariantMap record{{QStringLiteral("markdown"), QString()},
                       {QStringLiteral("updated_ms"), qint64(0)},
                       {QStringLiteral("exists"), false}};
    if (!ready(error))
        return record;
    QSqlQuery query(m_db);
    if (!run(query, QStringLiteral("SELECT body_markdown, updated_ms FROM pages WHERE file_id = ?"),
             {fileId}, error)) {
        return record;
    }
    if (query.next()) {
        record[QStringLiteral("markdown")] = query.value(0).toString();
        record[QStringLiteral("updated_ms")] = query.value(1).toLongLong();
        record[QStringLiteral("exists")] = true;
    }
    return record;
}

QVariantMap KnowledgeStore::pageRecordForPath(const QString &path, QString *error) const
{
    setError(error, QString());
    QVariantMap record{{QStringLiteral("markdown"), QString()},
                       {QStringLiteral("updated_ms"), qint64(0)},
                       {QStringLiteral("exists"), false}};
    if (!ready(error))
        return record;
    const QString pathKey = normalizePathKey(path);
    if (pathKey.isEmpty())
        return record;
    QSqlQuery query(m_db);
    if (!run(query, QStringLiteral("SELECT p.body_markdown, p.updated_ms FROM pages p "
                                   "JOIN files f ON f.file_id = p.file_id WHERE f.path_key = ?"),
             {pathKey}, error)) {
        return record;
    }
    if (query.next()) {
        record[QStringLiteral("markdown")] = query.value(0).toString();
        record[QStringLiteral("updated_ms")] = query.value(1).toLongLong();
        record[QStringLiteral("exists")] = true;
    }
    return record;
}

KnowledgeStore::PageSaveResult KnowledgeStore::savePageIfVersion(const QString &fileId,
                                                                 const QString &markdown,
                                                                 qint64 expectedUpdatedMs,
                                                                 QString *error)
{
    setError(error, QString());
    PageSaveResult result;
    if (!ready(error))
        return result;
    if (!beginTransaction(error))
        return result;

    QSqlQuery file(m_db);
    if (!run(file, QStringLiteral("SELECT path FROM files WHERE file_id = ?"), {fileId}, error)) {
        rollbackTransaction();
        return result;
    }
    if (!file.next()) {
        rollbackTransaction();
        setError(error, QStringLiteral("no file exists with that identity"));
        return result;
    }
    QString title = QFileInfo(file.value(0).toString()).fileName();
    if (title.isEmpty())
        title = QStringLiteral("Page");

    QSqlQuery current(m_db);
    if (!run(current, QStringLiteral("SELECT body_markdown, updated_ms FROM pages WHERE file_id = ?"),
             {fileId}, error)) {
        rollbackTransaction();
        return result;
    }
    const bool exists = current.next();
    const qint64 storedMs = exists ? current.value(1).toLongLong() : 0;
    if (expectedUpdatedMs >= 0 && storedMs != expectedUpdatedMs) {
        rollbackTransaction();
        result.status = PageSaveStatus::Conflict;
        result.updatedMs = storedMs;
        result.currentMarkdown = exists ? current.value(0).toString() : QString();
        return result;
    }

    // Strictly increasing, so two writes in the same millisecond (or a clock
    // step back) still read as different versions.
    const qint64 now = std::max(nowMs(), storedMs + 1);
    QSqlQuery upsert(m_db);
    if (!run(upsert,
             QStringLiteral("INSERT INTO pages (page_id, file_id, title, body_markdown, "
                            "sort_order, created_ms, updated_ms) VALUES (?, ?, ?, ?, 0, ?, ?) "
                            "ON CONFLICT(page_id) DO UPDATE SET "
                            "body_markdown = excluded.body_markdown, "
                            "updated_ms = excluded.updated_ms"),
             {fileId, fileId, title, markdown, now, now}, error)) {
        rollbackTransaction();
        return result;
    }
    if (!commitTransaction(error)) {
        rollbackTransaction();
        return result;
    }
    result.status = PageSaveStatus::Saved;
    result.updatedMs = now;
    return result;
}

bool KnowledgeStore::saveView(const QVariantMap &view, QString *error)
{
    setError(error, QString());
    if (!ready(error))
        return false;

    const QString name = view.value(QStringLiteral("name")).toString().trimmed();
    if (name.isEmpty()) {
        setError(error, QStringLiteral("a saved view needs a name"));
        return false;
    }
    const QString viewType = view.value(QStringLiteral("view_type")).toString();
    static const QStringList viewTypes = {QStringLiteral("list"), QStringLiteral("board"),
                                          QStringLiteral("calendar"), QStringLiteral("gallery")};
    if (!viewTypes.contains(viewType)) {
        setError(error, QStringLiteral("unsupported view type '%1'").arg(viewType));
        return false;
    }

    QVariantMap queryMap;
    const QVariant queryValue = view.value(QStringLiteral("query"));
    if (queryValue.metaType().id() == QMetaType::QVariantMap && !queryValue.toMap().isEmpty()) {
        queryMap = queryValue.toMap();
    } else if (queryValue.metaType().id() == QMetaType::QString
               && !queryValue.toString().trimmed().isEmpty()) {
        const QJsonDocument document = QJsonDocument::fromJson(queryValue.toString().toUtf8());
        if (!document.isObject()) {
            setError(error, QStringLiteral("saved view query is not a JSON object"));
            return false;
        }
        queryMap = document.object().toVariantMap();
    } else if (view.value(QStringLiteral("query_json")).metaType().id() == QMetaType::QString
               && !view.value(QStringLiteral("query_json")).toString().trimmed().isEmpty()) {
        const QJsonDocument document =
            QJsonDocument::fromJson(view.value(QStringLiteral("query_json")).toString().toUtf8());
        if (!document.isObject()) {
            setError(error, QStringLiteral("saved view query is not a JSON object"));
            return false;
        }
        queryMap = document.object().toVariantMap();
    }
    if (!queryMap.isEmpty()) {
        if (queryMap.contains(QStringLiteral("version"))
            && queryMap.value(QStringLiteral("version")).toInt() != 1) {
            setError(error, QStringLiteral("unsupported query AST version %1")
                                .arg(queryMap.value(QStringLiteral("version")).toInt()));
            return false;
        }
        QString fragment;
        QVariantList binds;
        if (!compileQueryNode(queryMap, 0, &fragment, &binds, error))
            return false;
    }
    const QString queryJson =
        queryMap.isEmpty()
            ? QStringLiteral("{}")
            : QString::fromUtf8(
                  QJsonDocument(QJsonObject::fromVariantMap(queryMap)).toJson(QJsonDocument::Compact));

    QString presentationJson = QStringLiteral("{}");
    const QVariant presentationValue = view.value(QStringLiteral("presentation"));
    if (presentationValue.metaType().id() == QMetaType::QVariantMap
        && !presentationValue.toMap().isEmpty()) {
        presentationJson = QString::fromUtf8(
            QJsonDocument(QJsonObject::fromVariantMap(presentationValue.toMap()))
                .toJson(QJsonDocument::Compact));
    } else if (presentationValue.metaType().id() == QMetaType::QString
               && !presentationValue.toString().trimmed().isEmpty()) {
        const QJsonDocument document =
            QJsonDocument::fromJson(presentationValue.toString().toUtf8());
        if (!document.isObject()) {
            setError(error, QStringLiteral("saved view presentation is not a JSON object"));
            return false;
        }
        presentationJson = QString::fromUtf8(document.toJson(QJsonDocument::Compact));
    } else if (view.value(QStringLiteral("presentation_json")).metaType().id()
                   == QMetaType::QString
               && !view.value(QStringLiteral("presentation_json")).toString().trimmed().isEmpty()) {
        const QJsonDocument document = QJsonDocument::fromJson(
            view.value(QStringLiteral("presentation_json")).toString().toUtf8());
        if (!document.isObject()) {
            setError(error, QStringLiteral("saved view presentation is not a JSON object"));
            return false;
        }
        presentationJson = QString::fromUtf8(document.toJson(QJsonDocument::Compact));
    }

    QString viewId = view.value(QStringLiteral("view_id")).toString().trimmed();
    if (viewId.isEmpty())
        viewId = newId();
    const int sortOrder = view.value(QStringLiteral("sort_order"), 0).toInt();
    const qint64 now = nowMs();

    QSqlQuery upsert(m_db);
    return run(upsert,
               QStringLiteral("INSERT INTO saved_views (view_id, name, view_type, query_json, "
                              "presentation_json, sort_order, created_ms, updated_ms) "
                              "VALUES (?, ?, ?, ?, ?, ?, ?, ?) "
                              "ON CONFLICT(view_id) DO UPDATE SET name = excluded.name, "
                              "view_type = excluded.view_type, "
                              "query_json = excluded.query_json, "
                              "presentation_json = excluded.presentation_json, "
                              "sort_order = excluded.sort_order, "
                              "updated_ms = excluded.updated_ms"),
               {viewId, name, viewType, queryJson, presentationJson, sortOrder, now, now}, error);
}

QVariantList KnowledgeStore::savedViews(QString *error) const
{
    setError(error, QString());
    QVariantList views;
    if (!ready(error))
        return views;
    QSqlQuery query(m_db);
    if (!run(query,
             QStringLiteral("SELECT view_id, name, view_type, query_json, presentation_json, "
                            "sort_order, created_ms, updated_ms FROM saved_views "
                            "ORDER BY sort_order, name COLLATE NOCASE, view_id"),
             {}, error)) {
        return views;
    }
    while (query.next()) {
        const QString queryJson = query.value(3).toString();
        const QString presentationJson = query.value(4).toString();
        QVariantMap view = {
            {QStringLiteral("view_id"), query.value(0).toString()},
            {QStringLiteral("name"), query.value(1).toString()},
            {QStringLiteral("view_type"), query.value(2).toString()},
            {QStringLiteral("query"),
             QJsonDocument::fromJson(queryJson.toUtf8()).object().toVariantMap()},
            {QStringLiteral("query_json"), queryJson},
            {QStringLiteral("presentation"),
             QJsonDocument::fromJson(presentationJson.toUtf8()).object().toVariantMap()},
            {QStringLiteral("presentation_json"), presentationJson},
            {QStringLiteral("sort_order"), query.value(5).toInt()},
            {QStringLiteral("created_ms"), query.value(6).toLongLong()},
            {QStringLiteral("updated_ms"), query.value(7).toLongLong()},
        };
        views.append(view);
    }
    return views;
}

QVariantList KnowledgeStore::propertyDefinitions(QString *error) const
{
    setError(error, QString());
    QVariantList definitions;
    if (!ready(error))
        return definitions;

    QSqlQuery query(m_db);
    if (!run(query,
             QStringLiteral("SELECT property_id, key, label, value_type, options_json, searchable "
                            "FROM property_definitions ORDER BY key"),
             {}, error)) {
        return definitions;
    }

    while (query.next()) {
        const QByteArray optionsJson = query.value(4).toByteArray();
        QJsonParseError parseError;
        const QJsonDocument optionsDocument = QJsonDocument::fromJson(optionsJson, &parseError);
        if (parseError.error != QJsonParseError::NoError || !optionsDocument.isArray()) {
            setError(error, QStringLiteral("stored options for property '%1' are invalid")
                                .arg(query.value(1).toString()));
            return {};
        }
        definitions.append(QVariantMap{
            {QStringLiteral("property_id"), query.value(0).toString()},
            {QStringLiteral("key"), query.value(1).toString()},
            {QStringLiteral("label"), query.value(2).toString()},
            {QStringLiteral("value_type"), query.value(3).toString()},
            {QStringLiteral("options"), optionsDocument.array().toVariantList()},
            {QStringLiteral("searchable"), query.value(5).toBool()},
        });
    }
    return definitions;
}

bool KnowledgeStore::removeView(const QString &viewId, QString *error)
{
    setError(error, QString());
    if (!ready(error))
        return false;
    QSqlQuery remove(m_db);
    if (!run(remove, QStringLiteral("DELETE FROM saved_views WHERE view_id = ?"), {viewId},
             error)) {
        return false;
    }
    if (remove.numRowsAffected() == 0) {
        setError(error, QStringLiteral("no saved view exists with that identity"));
        return false;
    }
    return true;
}

bool KnowledgeStore::backupTo(const QString &destination, QString *error)
{
    setError(error, QString());
    if (!ready(error))
        return false;
    if (destination.trimmed().isEmpty()) {
        setError(error, QStringLiteral("backup destination is empty"));
        return false;
    }
    if (QFileInfo::exists(destination)) {
        setError(error, QStringLiteral("backup destination already exists"));
        return false;
    }
    const QString parent = QFileInfo(destination).absolutePath();
    const bool parentExisted = QFileInfo::exists(parent);
    if (!QDir().mkpath(parent)) {
        setError(error, QStringLiteral("could not create backup folder: %1").arg(parent));
        return false;
    }
    // Backups contain page text and paths; keep them owner-only.
    if (!parentExisted
        && !QFile::setPermissions(parent, QFileDevice::ReadOwner | QFileDevice::WriteOwner
                                           | QFileDevice::ExeOwner)) {
        setError(error, QStringLiteral("could not restrict backup folder permissions"));
        return false;
    }

    // VACUUM INTO writes a consistent copy of the live database, including
    // committed WAL pages, without blocking writers or needing the -wal/-shm
    // files copied alongside it. SQLite takes a filename expression, not a
    // bound parameter, so the single-quote escape is required.
    QString quoted = destination;
    quoted.replace(QLatin1Char('\''), QLatin1String("''"));
    QSqlQuery backup(m_db);
    if (!backup.exec(QStringLiteral("VACUUM INTO '%1'").arg(quoted))) {
        setError(error, describeSqlError(backup.lastError()));
        return false;
    }
    if (!QFile::setPermissions(destination, QFileDevice::ReadOwner | QFileDevice::WriteOwner)) {
        QFile::remove(destination);
        setError(error, QStringLiteral("could not restrict backup file permissions"));
        return false;
    }
    return true;
}

bool KnowledgeStore::compileQueryNode(const QVariantMap &node, int depth, QString *sql,
                                      QVariantList *binds, QString *error) const
{
    if (depth > kMaxQueryDepth) {
        setError(error, QStringLiteral("knowledge query is nested too deeply"));
        return false;
    }

    const bool hasAll = node.contains(QStringLiteral("all"));
    const bool hasAny = node.contains(QStringLiteral("any"));
    const bool hasNone = node.contains(QStringLiteral("none"));
    const bool hasNot = node.contains(QStringLiteral("not"));

    if (hasAll || hasAny || hasNone || hasNot) {
        QStringList parts;

        if (hasAll) {
            const QVariantList children = node.value(QStringLiteral("all")).toList();
            if (children.isEmpty()) {
                parts.append(QStringLiteral("1"));
            } else {
                QStringList fragments;
                for (const QVariant &child : children) {
                    if (child.metaType().id() != QMetaType::QVariantMap) {
                        setError(error, QStringLiteral("every query clause must be an object"));
                        return false;
                    }
                    QString fragment;
                    if (!compileQueryNode(child.toMap(), depth + 1, &fragment, binds, error))
                        return false;
                    fragments.append(fragment);
                }
                parts.append(QStringLiteral("(%1)").arg(fragments.join(QStringLiteral(" AND "))));
            }
        }

        if (hasAny) {
            const QVariantList children = node.value(QStringLiteral("any")).toList();
            if (children.isEmpty()) {
                parts.append(QStringLiteral("0"));
            } else {
                QStringList fragments;
                for (const QVariant &child : children) {
                    if (child.metaType().id() != QMetaType::QVariantMap) {
                        setError(error, QStringLiteral("every query clause must be an object"));
                        return false;
                    }
                    QString fragment;
                    if (!compileQueryNode(child.toMap(), depth + 1, &fragment, binds, error))
                        return false;
                    fragments.append(fragment);
                }
                parts.append(QStringLiteral("(%1)").arg(fragments.join(QStringLiteral(" OR "))));
            }
        }

        if (hasNone) {
            const QVariantList children = node.value(QStringLiteral("none")).toList();
            QStringList fragments;
            for (const QVariant &child : children) {
                if (child.metaType().id() != QMetaType::QVariantMap) {
                    setError(error, QStringLiteral("every query clause must be an object"));
                    return false;
                }
                QString fragment;
                if (!compileQueryNode(child.toMap(), depth + 1, &fragment, binds, error))
                    return false;
                fragments.append(QStringLiteral("NOT (%1)").arg(fragment));
            }
            if (!fragments.isEmpty())
                parts.append(QStringLiteral("(%1)").arg(fragments.join(QStringLiteral(" AND "))));
        }

        if (hasNot) {
            const QVariant child = node.value(QStringLiteral("not"));
            if (child.metaType().id() != QMetaType::QVariantMap) {
                setError(error, QStringLiteral("a 'not' query clause must be an object"));
                return false;
            }
            QString fragment;
            if (!compileQueryNode(child.toMap(), depth + 1, &fragment, binds, error))
                return false;
            parts.append(QStringLiteral("NOT (%1)").arg(fragment));
        }

        *sql = parts.isEmpty() ? QStringLiteral("1")
                               : parts.join(QStringLiteral(" AND "));
        return true;
    }

    const QString field = node.value(QStringLiteral("field")).toString();
    const QString op = node.value(QStringLiteral("op")).toString();
    const QVariant value = node.value(QStringLiteral("value"));

    if (field == QStringLiteral("tag")) {
        QStringList names;
        if (value.metaType().id() == QMetaType::QStringList) {
            names = value.toStringList();
        } else if (value.metaType().id() == QMetaType::QVariantList) {
            for (const QVariant &entry : value.toList())
                names.append(entry.toString());
        } else {
            names.append(value.toString());
        }
        names.removeAll(QString());
        QStringList keys;
        for (const QString &name : names) {
            const QString key = name.trimmed().toCaseFolded();
            if (key.isEmpty()) {
                setError(error, QStringLiteral("tag filters need non-empty names"));
                return false;
            }
            keys.append(key);
        }
        if (keys.isEmpty()) {
            setError(error, QStringLiteral("tag filters need at least one name"));
            return false;
        }
        const QString inList = placeholders(keys.size()).join(QStringLiteral(", "));
        const QString exists = QStringLiteral(
            "EXISTS (SELECT 1 FROM file_tags ft JOIN tags t ON t.tag_id = ft.tag_id "
            "WHERE ft.file_id = files.file_id AND t.name_key IN (%1))")
                                   .arg(inList);

        const QString tagOp = op == QStringLiteral("has") ? QStringLiteral("has_any") : op;
        if (tagOp == QStringLiteral("has_any")) {
            *sql = exists;
            for (const QString &key : keys)
                binds->append(key);
            return true;
        }
        if (tagOp == QStringLiteral("has_all")) {
            *sql = QStringLiteral("(SELECT COUNT(DISTINCT t.name_key) FROM file_tags ft "
                                  "JOIN tags t ON t.tag_id = ft.tag_id WHERE ft.file_id = "
                                  "files.file_id AND t.name_key IN (%1)) >= ?")
                       .arg(inList);
            for (const QString &key : keys)
                binds->append(key);
            binds->append(keys.size());
            return true;
        }
        if (tagOp == QStringLiteral("has_none")) {
            *sql = QStringLiteral("NOT ") + exists;
            for (const QString &key : keys)
                binds->append(key);
            return true;
        }
        setError(error, QStringLiteral("unsupported tag operator '%1'").arg(op));
        return false;
    }

    if (field == QStringLiteral("rating")) {
        bool ok = false;
        const int rating = value.toInt(&ok);
        if (!ok || rating < 0 || rating > 5) {
            setError(error, QStringLiteral("rating filters need a value between 0 and 5"));
            return false;
        }
        static const QHash<QString, QString> operators = {
            {QStringLiteral("eq"), QStringLiteral("=")},
            {QStringLiteral("ne"), QStringLiteral("!=")},
            {QStringLiteral("gte"), QStringLiteral(">=")},
            {QStringLiteral("lte"), QStringLiteral("<=")},
            {QStringLiteral("gt"), QStringLiteral(">")},
            {QStringLiteral("lt"), QStringLiteral("<")},
        };
        if (!operators.contains(op)) {
            setError(error, QStringLiteral("unsupported rating operator '%1'").arg(op));
            return false;
        }
        *sql = QStringLiteral("files.rating %1 ?").arg(operators.value(op));
        binds->append(rating);
        return true;
    }

    if (field == QStringLiteral("missing")) {
        if (op != QStringLiteral("eq")) {
            setError(error, QStringLiteral("the missing field only supports 'eq'"));
            return false;
        }
        bool missing = false;
        if (!strictBool(value, &missing)) {
            setError(error, QStringLiteral("the missing field needs a boolean value"));
            return false;
        }
        *sql = missing ? QStringLiteral("files.missing_since_ms IS NOT NULL")
                       : QStringLiteral("files.missing_since_ms IS NULL");
        return true;
    }

    if (field == QStringLiteral("page")) {
        if (op == QStringLiteral("has")) {
            *sql = QStringLiteral("EXISTS (SELECT 1 FROM pages p WHERE p.file_id = files.file_id)");
            return true;
        }
        if (op == QStringLiteral("is_empty")) {
            *sql = QStringLiteral("NOT EXISTS (SELECT 1 FROM pages p "
                                  "WHERE p.file_id = files.file_id)");
            return true;
        }
        setError(error, QStringLiteral("unsupported page operator '%1'").arg(op));
        return false;
    }

    if (field == QStringLiteral("mime") || field == QStringLiteral("path")) {
        const QString column = field == QStringLiteral("mime")
            ? QStringLiteral("files.mime_type")
            : QStringLiteral("files.path_key");
        if (op == QStringLiteral("eq")) {
            *sql = QStringLiteral("%1 = ?").arg(column);
        } else if (op == QStringLiteral("contains")) {
            *sql = QStringLiteral("instr(COALESCE(%1, ''), ?) > 0").arg(column);
        } else if (op == QStringLiteral("prefix")) {
            *sql = QStringLiteral("instr(COALESCE(%1, ''), ?) = 1").arg(column);
        } else {
            setError(error, QStringLiteral("unsupported %1 operator '%2'").arg(field, op));
            return false;
        }
        const QString text = value.toString();
        if (text.isEmpty()) {
            setError(error, QStringLiteral("%1 filters need a non-empty value").arg(field));
            return false;
        }
        binds->append(text);
        return true;
    }

    if (field == QStringLiteral("property"))
        return compilePropertyClause(node, sql, binds, error);

    setError(error, QStringLiteral("unknown query field '%1'").arg(field));
    return false;
}

bool KnowledgeStore::compilePropertyClause(const QVariantMap &node, QString *sql,
                                           QVariantList *binds, QString *error) const
{
    const QString key = node.value(QStringLiteral("key")).toString();
    const QString op = node.value(QStringLiteral("op")).toString();
    const QVariant value = node.value(QStringLiteral("value"));

    PropertyInfo info;
    if (!propertyInfo(key, &info, error))
        return false;

    if (op == QStringLiteral("is_empty")) {
        *sql = QStringLiteral("NOT EXISTS (SELECT 1 FROM file_values v "
                              "WHERE v.file_id = files.file_id AND v.property_id = ?)");
        binds->append(info.propertyId);
        return true;
    }
    if (op == QStringLiteral("is_set")) {
        *sql = QStringLiteral("EXISTS (SELECT 1 FROM file_values v "
                              "WHERE v.file_id = files.file_id AND v.property_id = ?)");
        binds->append(info.propertyId);
        return true;
    }

    const QString prefix = QStringLiteral("EXISTS (SELECT 1 FROM file_values v "
                                          "WHERE v.file_id = files.file_id AND v.property_id = ? ");

    if (info.valueType == QStringLiteral("text")) {
        if (op == QStringLiteral("eq") || op == QStringLiteral("ne")) {
            if (value.metaType().id() != QMetaType::QString) {
                setError(error, QStringLiteral("property '%1' expects text").arg(key));
                return false;
            }
            *sql = (op == QStringLiteral("eq") ? prefix : QStringLiteral("NOT ") + prefix)
                + QStringLiteral("AND v.value_text = ?)");
            binds->append(info.propertyId);
            binds->append(value.toString());
            return true;
        }
        if (op == QStringLiteral("contains") || op == QStringLiteral("starts_with")) {
            if (value.metaType().id() != QMetaType::QString || value.toString().isEmpty()) {
                setError(error, QStringLiteral("property '%1' needs a text value").arg(key));
                return false;
            }
            *sql = prefix
                + (op == QStringLiteral("contains")
                       ? QStringLiteral("AND instr(v.value_text, ?) > 0)")
                       : QStringLiteral("AND instr(v.value_text, ?) = 1)"));
            binds->append(info.propertyId);
            binds->append(value.toString());
            return true;
        }
        setError(error, QStringLiteral("unsupported text property operator '%1'").arg(op));
        return false;
    }

    if (info.valueType == QStringLiteral("number")) {
        static const QHash<QString, QString> operators = {
            {QStringLiteral("eq"), QStringLiteral("=")},
            {QStringLiteral("ne"), QStringLiteral("!=")},
            {QStringLiteral("gte"), QStringLiteral(">=")},
            {QStringLiteral("lte"), QStringLiteral("<=")},
            {QStringLiteral("gt"), QStringLiteral(">")},
            {QStringLiteral("lt"), QStringLiteral("<")},
        };
        double number = 0.0;
        if (!operators.contains(op) || !strictDouble(value, &number)) {
            setError(error, QStringLiteral("invalid number filter for property '%1'").arg(key));
            return false;
        }
        if (op == QStringLiteral("ne")) {
            *sql = QStringLiteral("NOT ") + prefix
                + QStringLiteral("AND v.value_number = ?)");
        } else {
            *sql = prefix
                + QStringLiteral("AND v.value_number %1 ?)").arg(operators.value(op));
        }
        binds->append(info.propertyId);
        binds->append(number);
        return true;
    }

    if (info.valueType == QStringLiteral("boolean")) {
        bool boolean = false;
        if ((op != QStringLiteral("eq") && op != QStringLiteral("ne"))
            || !strictBool(value, &boolean)) {
            setError(error, QStringLiteral("invalid boolean filter for property '%1'").arg(key));
            return false;
        }
        *sql = (op == QStringLiteral("eq") ? prefix : QStringLiteral("NOT ") + prefix)
            + QStringLiteral("AND v.value_boolean = ?)");
        binds->append(info.propertyId);
        binds->append(boolean ? 1 : 0);
        return true;
    }

    if (info.valueType == QStringLiteral("date")) {
        if (op == QStringLiteral("within_days")) {
            bool ok = false;
            const int days = value.toInt(&ok);
            if (!ok || days < 0 || days > 3650) {
                setError(error, QStringLiteral("'within_days' needs 0-3650 days"));
                return false;
            }
            *sql = prefix
                + QStringLiteral("AND v.value_date >= date('now','localtime') "
                                 "AND v.value_date <= date('now','localtime', ?))");
            binds->append(info.propertyId);
            binds->append(QStringLiteral("+%1 days").arg(days));
            return true;
        }
        QString comparison;
        if (op == QStringLiteral("eq") || op == QStringLiteral("ne"))
            comparison = QStringLiteral("=");
        else if (op == QStringLiteral("before"))
            comparison = QStringLiteral("<");
        else if (op == QStringLiteral("after"))
            comparison = QStringLiteral(">");
        else {
            setError(error, QStringLiteral("unsupported date property operator '%1'").arg(op));
            return false;
        }
        const QString date = strictIsoDate(value);
        if (date.isEmpty()) {
            setError(error, QStringLiteral("property '%1' needs an ISO-8601 date").arg(key));
            return false;
        }
        // "ne X" is "no row equals X", matching every other property type.
        *sql = (op == QStringLiteral("ne") ? QStringLiteral("NOT ") + prefix : prefix)
            + QStringLiteral("AND v.value_date %1 ?)").arg(comparison);
        binds->append(info.propertyId);
        binds->append(date);
        return true;
    }

    if (info.valueType == QStringLiteral("enum")) {
        if (op != QStringLiteral("eq") && op != QStringLiteral("ne")) {
            setError(error, QStringLiteral("unsupported enum property operator '%1'").arg(op));
            return false;
        }
        const QString candidate = value.toString();
        bool known = false;
        for (const QVariant &raw : info.options) {
            if (raw.toMap().value(QStringLiteral("value")).toString() == candidate) {
                known = true;
                break;
            }
        }
        if (!known) {
            setError(error, QStringLiteral("'%1' is not an option of property '%2'")
                                .arg(candidate, key));
            return false;
        }
        *sql = (op == QStringLiteral("eq") ? prefix : QStringLiteral("NOT ") + prefix)
            + QStringLiteral("AND v.value_text = ?)");
        binds->append(info.propertyId);
        binds->append(candidate);
        return true;
    }

    setError(error, QStringLiteral("unsupported property type '%1'").arg(info.valueType));
    return false;
}

QVariantMap KnowledgeStore::query(const QVariantMap &ast, int limit, int offset, QString *error)
{
    setError(error, QString());
    QVariantMap result = {
        {QStringLiteral("rows"), QVariantList()},
        {QStringLiteral("total"), 0},
        {QStringLiteral("error"), QString()},
    };
    const auto fail = [&result, this]() {
        result.insert(QStringLiteral("rows"), QVariantList());
        result.insert(QStringLiteral("total"), 0);
        result.insert(QStringLiteral("error"), m_lastError);
        return result;
    };

    if (!ready(error))
        return fail();
    if (limit < 0 || offset < 0) {
        setError(error, QStringLiteral("query limit and offset must not be negative"));
        return fail();
    }
    if (ast.contains(QStringLiteral("version")) && ast.value(QStringLiteral("version")).toInt() != 1) {
        setError(error, QStringLiteral("unsupported query AST version %1")
                            .arg(ast.value(QStringLiteral("version")).toInt()));
        return fail();
    }

    QString where = QStringLiteral("1");
    QVariantList binds;
    if (!ast.isEmpty() && !compileQueryNode(ast, 0, &where, &binds, error))
        return fail();

    QSqlQuery count(m_db);
    if (!run(count, QStringLiteral("SELECT COUNT(*) FROM files WHERE ") + where, binds, error))
        return fail();
    if (!count.next()) {
        setError(error, QStringLiteral("the database did not return a result count"));
        return fail();
    }
    const int total = count.value(0).toInt();

    QVariantList rowBinds = binds;
    rowBinds.append(limit);
    rowBinds.append(offset);
    QSqlQuery rowsQuery(m_db);
    if (!run(rowsQuery,
             QStringLiteral("SELECT file_id, path, path_key, rating, missing_since_ms, "
                            "mime_type, size_bytes, mtime_ms FROM files WHERE ")
                 + where
                 + QStringLiteral(" ORDER BY path_key ASC LIMIT ? OFFSET ?"),
             rowBinds, error)) {
        return fail();
    }

    QVariantList rows;
    while (rowsQuery.next()) {
        const QString fileId = rowsQuery.value(0).toString();
        const QString path = rowsQuery.value(1).toString();
        const QFileInfo info(path);
        QVariantMap row = {
            {QStringLiteral("file_id"), fileId},
            {QStringLiteral("path"), path},
            {QStringLiteral("path_key"), rowsQuery.value(2).toString()},
            {QStringLiteral("name"), info.fileName()},
            {QStringLiteral("is_dir"), info.isDir()},
            {QStringLiteral("rating"),
             rowsQuery.value(3).isNull() ? 0 : rowsQuery.value(3).toInt()},
            {QStringLiteral("missing"), !rowsQuery.value(4).isNull()},
            {QStringLiteral("mime_type"), rowsQuery.value(5).toString()},
            {QStringLiteral("size_bytes"), rowsQuery.value(6).toLongLong()},
            {QStringLiteral("mtime_ms"), rowsQuery.value(7).toLongLong()},
        };
        if (!appendFileDetails(fileId, &row, error))
            return fail();
        rows.append(row);
    }

    result.insert(QStringLiteral("rows"), rows);
    result.insert(QStringLiteral("total"), total);
    return result;
}

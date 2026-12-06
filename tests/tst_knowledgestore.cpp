#include "services/knowledgestore.h"

#include <QDate>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QDateTime>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QSqlRecord>
#include <QTemporaryDir>
#include <QTest>
#include <QUuid>

#include <thread>

namespace {

// A deliberately plain SQLite connection, used only to inspect or disturb the
// database underneath the store. It never shares the store's connection.
class RawConnection
{
public:
    explicit RawConnection(const QString &dbPath)
        : m_name(QStringLiteral("raw-%1")
                     .arg(QUuid::createUuid().toString(QUuid::WithoutBraces)))
    {
        m_db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), m_name);
        m_db.setDatabaseName(dbPath);
    }

    ~RawConnection()
    {
        m_db.close();
        m_db = QSqlDatabase();
        QSqlDatabase::removeDatabase(m_name);
    }

    bool open(QString *error = nullptr)
    {
        if (m_db.open())
            return true;
        if (error)
            *error = m_db.lastError().text();
        return false;
    }

    bool exec(const QString &sql, const QVariantList &binds = {}, QString *error = nullptr)
    {
        QSqlQuery query(m_db);
        if (!query.prepare(sql)) {
            if (error)
                *error = query.lastError().text();
            return false;
        }
        for (const QVariant &bind : binds)
            query.addBindValue(bind);
        if (query.exec())
            return true;
        if (error)
            *error = query.lastError().text();
        return false;
    }

    bool fetchAll(const QString &sql, const QVariantList &binds,
                  QList<QVariantList> *rows, QString *error = nullptr)
    {
        QSqlQuery query(m_db);
        if (!query.prepare(sql)) {
            if (error)
                *error = query.lastError().text();
            return false;
        }
        for (const QVariant &bind : binds)
            query.addBindValue(bind);
        if (!query.exec()) {
            if (error)
                *error = query.lastError().text();
            return false;
        }
        while (query.next()) {
            QVariantList row;
            const QSqlRecord record = query.record();
            for (int i = 0; i < record.count(); ++i)
                row.append(query.value(i));
            rows->append(row);
        }
        return true;
    }

    QVariant scalar(const QString &sql, const QVariantList &binds = {}, bool *ok = nullptr)
    {
        QList<QVariantList> rows;
        const bool fetched = fetchAll(sql, binds, &rows);
        if (ok)
            *ok = fetched && !rows.isEmpty();
        return rows.isEmpty() ? QVariant() : rows.first().value(0);
    }

private:
    QString m_name;
    QSqlDatabase m_db;
};

QStringList tableNames(const QString &dbPath)
{
    RawConnection raw(dbPath);
    QString error;
    if (!raw.open(&error))
        return {};
    QList<QVariantList> rows;
    if (!raw.fetchAll(QStringLiteral("SELECT name FROM sqlite_master "
                                     "WHERE type='table' AND name NOT LIKE 'sqlite_%'"),
                      {}, &rows, &error)) {
        return {};
    }
    QStringList names;
    for (const QVariantList &row : rows)
        names.append(row.value(0).toString());
    names.sort();
    return names;
}

int rawUserVersion(const QString &dbPath)
{
    RawConnection raw(dbPath);
    if (!raw.open())
        return -2;
    bool ok = false;
    const QVariant value = raw.scalar(QStringLiteral("PRAGMA user_version"), {}, &ok);
    return ok ? value.toInt() : -3;
}

QVariantMap tagByName(const QVariantList &tags, const QString &name)
{
    for (const QVariant &entry : tags) {
        const QVariantMap tag = entry.toMap();
        if (tag.value(QStringLiteral("name")).toString().compare(name, Qt::CaseInsensitive) == 0)
            return tag;
    }
    return {};
}

QStringList tagNames(const QVariantList &tags)
{
    QStringList names;
    for (const QVariant &entry : tags)
        names.append(entry.toMap().value(QStringLiteral("name")).toString());
    return names;
}

} // namespace

class TestKnowledgeStore : public QObject
{
    Q_OBJECT

private slots:
    void freshDatabaseMigratesToVersionOne();
    void migrationFromV0RollsForward();
    void failedMigrationLeavesTheDatabaseUntouched();
    void futureSchemaIsRefusedWithoutChangingIt();
    void openFailsSoftForAnUnusablePath();
    void fileIdsAreStableAcrossEquivalentPaths();
    void upsertUpdatesMetadataWithoutTouchingKnowledge();
    void duplicateContentHashKeepsDistinctFileIds();
    void relinkKeepsTheFileIdAndRefusesCollisions();
    void missingFilesAreMarkedNotDeleted();
    void ratingRangeIsEnforced();
    void tagNamesAreCaseFoldedAndSlotsAreStable();
    void tagsPersistAndTrackUsage();
    void explicitTagSlotsOverrideAndAreValidated();
    void exactlyOneValueIsEnforced();
    void setValueValidatesPropertyTypes();
    void propertyDefinitionsAreUpsertedAndTyped();
    void propertyDefinitionsSurviveCloseAndReopen();
    void deletingAFileCascadesValuesTagsAndPages();
    void storeConnectionEnforcesForeignKeys();
    void propertyOperatorMatrix();
    void markdownRoundTripsUtf8AndLargeText();
    void pageUpsertKeepsOnePagePerFile();
    void savedViewsRoundTrip();
    void secondConnectionBusyIsRetryable();
    void queryFiltersPaginatesAndCounts();
    void queryRejectsUnknownFieldsAndBindsInjectionStrings();
    void callsFromAnotherThreadFailSoft();
    void newRowsCaptureFileMetadata();
    void symlinkedFolderScopeMatchesCanonicalKeys();
    void backupCreatesConsistentCopy();
};

void TestKnowledgeStore::freshDatabaseMigratesToVersionOne()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QVERIFY(QSqlDatabase::isDriverAvailable(QStringLiteral("QSQLITE")));

    KnowledgeStore store(dir.filePath(QStringLiteral("knowledge.sqlite")));
    QString error;
    QVERIFY2(store.open(&error), qPrintable(error));
    QVERIFY(store.isOpen());
    QCOMPARE(store.userVersion(), KnowledgeStore::kSchemaVersion);
    QVERIFY(store.lastError().isEmpty());

    QCOMPARE(tableNames(store.databasePath()),
             QStringList({QStringLiteral("file_tags"), QStringLiteral("file_values"),
                          QStringLiteral("files"), QStringLiteral("pages"),
                          QStringLiteral("property_definitions"),
                          QStringLiteral("saved_views"), QStringLiteral("tags")}));

    RawConnection raw(store.databasePath());
    QVERIFY(raw.open(&error));
    QCOMPARE(raw.scalar(QStringLiteral("PRAGMA journal_mode")).toString(),
             QStringLiteral("wal"));

    bool ok = false;
    QCOMPARE(raw.scalar(QStringLiteral("SELECT dflt_value FROM pragma_table_info("
                                       "'property_definitions') WHERE name='scope_key'"),
                        {}, &ok)
                 .toString(),
             QStringLiteral("''"));
    QVERIFY(ok);
    QCOMPARE(raw.scalar(QStringLiteral("SELECT dflt_value FROM pragma_table_info('tags') "
                                       "WHERE name='color_slot'"),
                        {}, &ok)
                 .toString(),
             QStringLiteral("0"));
    QVERIFY(ok);
}

void TestKnowledgeStore::migrationFromV0RollsForward()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dbPath = dir.filePath(QStringLiteral("knowledge.sqlite"));

    {
        RawConnection raw(dbPath);
        QString error;
        QVERIFY(raw.open(&error));
        QVERIFY2(raw.exec(QStringLiteral("CREATE TABLE legacy_marker (id INTEGER)"), {}, &error),
                 qPrintable(error));
        QVERIFY2(raw.exec(QStringLiteral("INSERT INTO legacy_marker VALUES (7)"), {}, &error),
                 qPrintable(error));
        QVERIFY2(raw.exec(QStringLiteral("PRAGMA user_version = 0"), {}, &error), qPrintable(error));
    }
    QCOMPARE(rawUserVersion(dbPath), 0);

    KnowledgeStore store(dbPath);
    QString error;
    QVERIFY2(store.open(&error), qPrintable(error));
    QCOMPARE(store.userVersion(), 1);
    QVERIFY(tableNames(dbPath).contains(QStringLiteral("files")));

    RawConnection raw(dbPath);
    QVERIFY(raw.open(&error));
    bool ok = false;
    QCOMPARE(raw.scalar(QStringLiteral("SELECT id FROM legacy_marker"), {}, &ok).toInt(), 7);
    QVERIFY(ok);
}

void TestKnowledgeStore::failedMigrationLeavesTheDatabaseUntouched()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dbPath = dir.filePath(QStringLiteral("knowledge.sqlite"));

    {
        RawConnection raw(dbPath);
        QString error;
        QVERIFY(raw.open(&error));
        // A v0 database that already owns a conflicting `files` object makes
        // the v1 migration fail halfway through its statement list.
        QVERIFY2(raw.exec(QStringLiteral("CREATE TABLE files (dummy TEXT)"), {}, &error),
                 qPrintable(error));
        QVERIFY2(raw.exec(QStringLiteral("PRAGMA user_version = 0"), {}, &error), qPrintable(error));
    }

    {
        KnowledgeStore store(dbPath);
        QString error;
        QVERIFY(!store.open(&error));
        QVERIFY(!error.isEmpty());
        QVERIFY(!store.isOpen());
    }

    QCOMPARE(rawUserVersion(dbPath), 0);
    QCOMPARE(tableNames(dbPath), QStringList({QStringLiteral("files")}));

    RawConnection raw(dbPath);
    QString error;
    QVERIFY(raw.open(&error));
    QList<QVariantList> columns;
    QVERIFY2(raw.fetchAll(QStringLiteral("SELECT name FROM pragma_table_info('files')"), {},
                          &columns, &error),
             qPrintable(error));
    QCOMPARE(columns.value(0).value(0).toString(), QStringLiteral("dummy"));
    QVERIFY2(raw.exec(QStringLiteral("DROP TABLE files"), {}, &error), qPrintable(error));

    // The same file is still usable once the conflict is gone.
    KnowledgeStore retry(dbPath);
    QVERIFY2(retry.open(&error), qPrintable(error));
    QCOMPARE(retry.userVersion(), 1);
}

void TestKnowledgeStore::futureSchemaIsRefusedWithoutChangingIt()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dbPath = dir.filePath(QStringLiteral("knowledge.sqlite"));

    {
        RawConnection raw(dbPath);
        QString error;
        QVERIFY(raw.open(&error));
        QVERIFY2(raw.exec(QStringLiteral("PRAGMA user_version = 99"), {}, &error), qPrintable(error));
        QVERIFY2(raw.exec(QStringLiteral("CREATE TABLE future_only (x INTEGER)"), {}, &error),
                 qPrintable(error));
    }

    KnowledgeStore store(dbPath);
    QString error;
    QVERIFY(!store.open(&error));
    QVERIFY(error.contains(QStringLiteral("99")) || error.contains(QStringLiteral("newer")));
    QCOMPARE(rawUserVersion(dbPath), 99);
    QVERIFY(tableNames(dbPath).contains(QStringLiteral("future_only")));
    QVERIFY(!tableNames(dbPath).contains(QStringLiteral("file_tags")));
}

void TestKnowledgeStore::openFailsSoftForAnUnusablePath()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString blocker = dir.filePath(QStringLiteral("blocker"));
    {
        QFile file(blocker);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("not a directory");
    }

    KnowledgeStore store(blocker + QStringLiteral("/knowledge.sqlite"));
    QString error;
    QVERIFY(!store.open(&error));
    QVERIFY(!error.isEmpty());
    QVERIFY(!store.isOpen());
    QCOMPARE(store.userVersion(), -1);
}

void TestKnowledgeStore::fileIdsAreStableAcrossEquivalentPaths()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString folder = dir.filePath(QStringLiteral("one"));
    QVERIFY(QDir().mkpath(folder));
    const QString filePath = folder + QStringLiteral("/note.txt");
    {
        QFile file(filePath);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("contents");
    }

    KnowledgeStore store(dir.filePath(QStringLiteral("knowledge.sqlite")));
    QString error;
    QVERIFY2(store.open(&error), qPrintable(error));

    const QString id = store.fileIdForPath(filePath, &error);
    QVERIFY2(!id.isEmpty(), qPrintable(error));
    QCOMPARE(store.fileIdForPath(folder + QStringLiteral("/./note.txt")), id);
    QCOMPARE(store.fileIdForPath(folder + QStringLiteral("/nested/../note.txt")), id);
    QCOMPARE(store.fileIdForPath(filePath + QStringLiteral("/")), id);

    const QString linkPath = folder + QStringLiteral("/link.txt");
    if (QFile::link(filePath, linkPath))
        QCOMPARE(store.fileIdForPath(linkPath), id);

    QVERIFY(store.upsertFile(filePath + QStringLiteral("/"), 8, 1234,
                             QStringLiteral("text/plain"), &error));
    const QVariantMap summary = store.knowledgeForPath(filePath, &error);
    QVERIFY2(error.isEmpty(), qPrintable(error));
    QVERIFY(summary.value(QStringLiteral("known")).toBool());
    QCOMPARE(summary.value(QStringLiteral("fileId")).toString(), id);
    // The display path keeps a usable absolute spelling, never a trailing slash.
    QCOMPARE(summary.value(QStringLiteral("path")).toString(), filePath);
}

void TestKnowledgeStore::upsertUpdatesMetadataWithoutTouchingKnowledge()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    KnowledgeStore store(dir.filePath(QStringLiteral("knowledge.sqlite")));
    QString error;
    QVERIFY2(store.open(&error), qPrintable(error));

    const QString path = dir.filePath(QStringLiteral("photo.jpg"));
    QVERIFY2(store.upsertFile(path, 10, 1000, QStringLiteral("image/jpeg"), &error),
             qPrintable(error));
    const QString id = store.fileIdForPath(path);
    QVERIFY(!id.isEmpty());
    QVERIFY2(store.setRating(id, 4, &error), qPrintable(error));
    QVERIFY2(store.setTag(id, QStringLiteral("keep"), -1, &error), qPrintable(error));
    QVERIFY2(store.savePage(id, QStringLiteral("# note"), &error), qPrintable(error));
    QVERIFY2(store.defineProperty(QStringLiteral("status"), QStringLiteral("Status"),
                                  QStringLiteral("text"), {}, &error),
             qPrintable(error));
    QVERIFY2(store.setValue(id, QStringLiteral("status"), QStringLiteral("open"), &error),
             qPrintable(error));

    QVERIFY2(store.upsertFile(path, 20, 2000, QStringLiteral("image/png"), &error),
             qPrintable(error));

    const QVariantMap summary = store.knowledgeForPath(path, &error);
    QCOMPARE(summary.value(QStringLiteral("rating")).toInt(), 4);
    QCOMPARE(tagNames(summary.value(QStringLiteral("tags")).toList()),
             QStringList({QStringLiteral("keep")}));
    QCOMPARE(summary.value(QStringLiteral("pageCount")).toInt(), 1);
    QCOMPARE(summary.value(QStringLiteral("values")).toMap().value(QStringLiteral("status"))
                 .toString(),
             QStringLiteral("open"));

    const QVariantMap result = store.query(QVariantMap(), 10, 0, &error);
    QVERIFY2(error.isEmpty(), qPrintable(error));
    QCOMPARE(result.value(QStringLiteral("total")).toInt(), 1);
    const QVariantMap row = result.value(QStringLiteral("rows")).toList().value(0).toMap();
    QCOMPARE(row.value(QStringLiteral("size_bytes")).toLongLong(), 20);
    QCOMPARE(row.value(QStringLiteral("mtime_ms")).toLongLong(), 2000);
    QCOMPARE(row.value(QStringLiteral("mime_type")).toString(), QStringLiteral("image/png"));
}

void TestKnowledgeStore::duplicateContentHashKeepsDistinctFileIds()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    KnowledgeStore store(dir.filePath(QStringLiteral("knowledge.sqlite")));
    QString error;
    QVERIFY2(store.open(&error), qPrintable(error));

    const QString first = dir.filePath(QStringLiteral("a.txt"));
    const QString second = dir.filePath(QStringLiteral("b.txt"));
    const QString firstId = store.fileIdForPath(first, &error);
    const QString secondId = store.fileIdForPath(second, &error);
    QVERIFY(!firstId.isEmpty());
    QVERIFY(!secondId.isEmpty());
    QVERIFY(firstId != secondId);

    const QString hash = QStringLiteral("9f86d081884c7d659a2feaa0c55ad015"
                                        "a3bf4f1b2b0b822cd15d6c15b0f00a08");
    QVERIFY2(store.setContentHash(firstId, hash, &error), qPrintable(error));
    QVERIFY2(store.setContentHash(secondId, hash, &error), qPrintable(error));

    QCOMPARE(store.fileIdForPath(first), firstId);
    QCOMPARE(store.fileIdForPath(second), secondId);
    bool ok = false;
    RawConnection raw(store.databasePath());
    QVERIFY(raw.open(&error));
    QCOMPARE(raw.scalar(QStringLiteral("SELECT COUNT(*) FROM files WHERE content_sha256 = ?"),
                        {hash}, &ok)
                 .toInt(),
             2);
    QVERIFY(ok);
}

void TestKnowledgeStore::relinkKeepsTheFileIdAndRefusesCollisions()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    KnowledgeStore store(dir.filePath(QStringLiteral("knowledge.sqlite")));
    QString error;
    QVERIFY2(store.open(&error), qPrintable(error));

    const QString oldPath = dir.filePath(QStringLiteral("old.txt"));
    const QString newPath = dir.filePath(QStringLiteral("new.txt"));
    const QString otherPath = dir.filePath(QStringLiteral("other.txt"));

    QVERIFY2(store.upsertFile(oldPath, 5, 100, QStringLiteral("text/plain"), &error),
             qPrintable(error));
    const QString id = store.fileIdForPath(oldPath);
    QVERIFY2(store.setRating(id, 5, &error), qPrintable(error));
    QVERIFY2(store.setTag(id, QStringLiteral("important"), -1, &error), qPrintable(error));
    QVERIFY2(store.savePage(id, QStringLiteral("moved with me"), &error), qPrintable(error));

    QVERIFY2(store.relinkFile(oldPath, newPath, &error), qPrintable(error));
    QCOMPARE(store.fileIdForPath(newPath), id);
    QCOMPARE(store.knowledgeForPath(oldPath).value(QStringLiteral("known")).toBool(), false);

    QVariantMap summary = store.knowledgeForPath(newPath, &error);
    QVERIFY2(summary.value(QStringLiteral("known")).toBool(), qPrintable(error));
    QCOMPARE(summary.value(QStringLiteral("rating")).toInt(), 5);
    QCOMPARE(tagNames(summary.value(QStringLiteral("tags")).toList()),
             QStringList({QStringLiteral("important")}));
    QCOMPARE(store.pageForFile(id), QStringLiteral("moved with me"));

    // A relink onto an already registered path must not merge two identities.
    QVERIFY2(store.upsertFile(otherPath, 1, 1, QStringLiteral("text/plain"), &error),
             qPrintable(error));
    const QString otherId = store.fileIdForPath(otherPath);
    QVERIFY(otherId != id);
    QVERIFY(!store.relinkFile(newPath, otherPath, &error));
    QVERIFY(!error.isEmpty());
    QCOMPARE(store.fileIdForPath(newPath), id);
    QCOMPARE(store.fileIdForPath(otherPath), otherId);
    QCOMPARE(store.knowledgeForPath(newPath).value(QStringLiteral("rating")).toInt(), 5);
}

void TestKnowledgeStore::missingFilesAreMarkedNotDeleted()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    KnowledgeStore store(dir.filePath(QStringLiteral("knowledge.sqlite")));
    QString error;
    QVERIFY2(store.open(&error), qPrintable(error));

    const QString path = dir.filePath(QStringLiteral("gone.txt"));
    const QString id = store.fileIdForPath(path, &error);
    QVERIFY2(store.setRating(id, 3, &error), qPrintable(error));

    QVERIFY2(store.markMissing(id, true, &error), qPrintable(error));
    QVariantMap summary = store.knowledgeForPath(path, &error);
    QCOMPARE(summary.value(QStringLiteral("missing")).toBool(), true);
    QCOMPARE(summary.value(QStringLiteral("rating")).toInt(), 3);
    QCOMPARE(store.knowledgeForPath(path).value(QStringLiteral("known")).toBool(), true);

    QVariantMap result = store.query(
        QVariantMap({{QStringLiteral("field"), QStringLiteral("missing")},
                     {QStringLiteral("op"), QStringLiteral("eq")},
                     {QStringLiteral("value"), true}}),
        10, 0, &error);
    QCOMPARE(result.value(QStringLiteral("total")).toInt(), 1);

    QVERIFY2(store.markMissing(id, false, &error), qPrintable(error));
    summary = store.knowledgeForPath(path, &error);
    QCOMPARE(summary.value(QStringLiteral("missing")).toBool(), false);
    QCOMPARE(summary.value(QStringLiteral("rating")).toInt(), 3);

    QVERIFY(!store.markMissing(QStringLiteral("no-such-file"), true, &error));
    QVERIFY(!error.isEmpty());
}

void TestKnowledgeStore::ratingRangeIsEnforced()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    KnowledgeStore store(dir.filePath(QStringLiteral("knowledge.sqlite")));
    QString error;
    QVERIFY2(store.open(&error), qPrintable(error));

    const QString id = store.fileIdForPath(dir.filePath(QStringLiteral("rated.txt")), &error);
    for (int rating = 0; rating <= 5; ++rating) {
        QVERIFY2(store.setRating(id, rating, &error), qPrintable(error));
        QCOMPARE(store.knowledgeForPath(dir.filePath(QStringLiteral("rated.txt")))
                     .value(QStringLiteral("rating"))
                     .toInt(),
                 rating);
    }

    QVERIFY(!store.setRating(id, 6, &error));
    QVERIFY(!error.isEmpty());
    QVERIFY(!store.setRating(id, -1, &error));
    QCOMPARE(store.knowledgeForPath(dir.filePath(QStringLiteral("rated.txt")))
                 .value(QStringLiteral("rating"))
                 .toInt(),
             5);
    QVERIFY(!store.setRating(QStringLiteral("no-such-file"), 3, &error));
}

void TestKnowledgeStore::tagNamesAreCaseFoldedAndSlotsAreStable()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    KnowledgeStore store(dir.filePath(QStringLiteral("knowledge.sqlite")));
    QString error;
    QVERIFY2(store.open(&error), qPrintable(error));

    const QString first = store.fileIdForPath(dir.filePath(QStringLiteral("one.txt")), &error);
    const QString second = store.fileIdForPath(dir.filePath(QStringLiteral("two.txt")), &error);
    QVERIFY2(store.setTag(first, QStringLiteral("Review"), -1, &error), qPrintable(error));
    QVERIFY2(store.setTag(first, QStringLiteral("review"), -1, &error), qPrintable(error));
    QVERIFY2(store.setTag(first, QStringLiteral("  REVIEW  "), -1, &error), qPrintable(error));

    QVariantMap summary = store.knowledgeForPath(dir.filePath(QStringLiteral("one.txt")), &error);
    QCOMPARE(summary.value(QStringLiteral("tags")).toList().size(), 1);
    QCOMPARE(tagNames(summary.value(QStringLiteral("tags")).toList()),
             QStringList({QStringLiteral("Review")}));
    const int slot = summary.value(QStringLiteral("tags"))
                         .toList()
                         .value(0)
                         .toMap()
                         .value(QStringLiteral("color_slot"))
                         .toInt();
    QVERIFY(slot >= 0 && slot <= 7);
    QCOMPARE(KnowledgeStore::defaultTagColorSlot(QStringLiteral("Review")), slot);
    QCOMPARE(KnowledgeStore::defaultTagColorSlot(QStringLiteral("rEvIeW")), slot);

    QVERIFY2(store.setTag(second, QStringLiteral("REVIEW"), -1, &error), qPrintable(error));
    summary = store.knowledgeForPath(dir.filePath(QStringLiteral("two.txt")), &error);
    QCOMPARE(summary.value(QStringLiteral("tags"))
                 .toList()
                 .value(0)
                 .toMap()
                 .value(QStringLiteral("color_slot"))
                 .toInt(),
             slot);

    QVERIFY2(store.removeTag(first, QStringLiteral("ReViEw"), &error), qPrintable(error));
    QVERIFY(store.knowledgeForPath(dir.filePath(QStringLiteral("one.txt")))
                .value(QStringLiteral("tags"))
                .toList()
                .isEmpty());
    QCOMPARE(store.knowledgeForPath(dir.filePath(QStringLiteral("two.txt")))
                 .value(QStringLiteral("tags"))
                 .toList()
                 .size(),
             1);
}

void TestKnowledgeStore::tagsPersistAndTrackUsage()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    KnowledgeStore store(dir.filePath(QStringLiteral("knowledge.sqlite")));
    QString error;
    QVERIFY2(store.open(&error), qPrintable(error));

    const QString first = store.fileIdForPath(dir.filePath(QStringLiteral("one.txt")), &error);
    const QString second = store.fileIdForPath(dir.filePath(QStringLiteral("two.txt")), &error);
    QVERIFY2(store.setTag(first, QStringLiteral("Alpha"), 2, &error), qPrintable(error));
    QVERIFY2(store.setTag(first, QStringLiteral("Beta"), 3, &error), qPrintable(error));
    QVariantList tags = store.tags(&error);
    QVERIFY2(error.isEmpty(), qPrintable(error));
    QCOMPARE(tags.size(), 2);
    QCOMPARE(tags.first().toMap().value(QStringLiteral("name")).toString(), QStringLiteral("Alpha"));
    QCOMPARE(tags.first().toMap().value(QStringLiteral("usage")).toInt(), 1);
    QCOMPARE(tags.last().toMap().value(QStringLiteral("name")).toString(), QStringLiteral("Beta"));

    QVERIFY2(store.setTag(second, QStringLiteral("alpha"), -1, &error), qPrintable(error));
    tags = store.tags(&error);
    QCOMPARE(tagByName(tags, QStringLiteral("Alpha")).value(QStringLiteral("usage")).toInt(), 2);
    QVERIFY2(store.removeTag(first, QStringLiteral("ALPHA"), &error), qPrintable(error));
    tags = store.tags(&error);
    QCOMPARE(tagByName(tags, QStringLiteral("Alpha")).value(QStringLiteral("usage")).toInt(), 1);

    store.close();
    QVERIFY2(store.open(&error), qPrintable(error));
    tags = store.tags(&error);
    QVERIFY2(error.isEmpty(), qPrintable(error));
    QCOMPARE(tagByName(tags, QStringLiteral("Alpha")).value(QStringLiteral("usage")).toInt(), 1);
    QCOMPARE(tagByName(tags, QStringLiteral("Beta")).value(QStringLiteral("usage")).toInt(), 1);
    QVERIFY2(store.removeTag(second, QStringLiteral("Alpha"), &error), qPrintable(error));
    tags = store.tags(&error);
    QCOMPARE(tagByName(tags, QStringLiteral("Alpha")).value(QStringLiteral("usage")).toInt(), 0);
}

void TestKnowledgeStore::explicitTagSlotsOverrideAndAreValidated()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    KnowledgeStore store(dir.filePath(QStringLiteral("knowledge.sqlite")));
    QString error;
    QVERIFY2(store.open(&error), qPrintable(error));

    const QString path = dir.filePath(QStringLiteral("file.txt"));
    const QString id = store.fileIdForPath(path, &error);
    QVERIFY2(store.setTag(id, QStringLiteral("focus"), 3, &error), qPrintable(error));
    QVariantMap tag = tagByName(store.knowledgeForPath(path).value(QStringLiteral("tags")).toList(),
                                QStringLiteral("focus"));
    QCOMPARE(tag.value(QStringLiteral("color_slot")).toInt(), 3);

    QVERIFY2(store.setTag(id, QStringLiteral("focus"), 7, &error), qPrintable(error));
    tag = tagByName(store.knowledgeForPath(path).value(QStringLiteral("tags")).toList(),
                    QStringLiteral("focus"));
    QCOMPARE(tag.value(QStringLiteral("color_slot")).toInt(), 7);
    const QString tagId = tag.value(QStringLiteral("tag_id")).toString();
    QVERIFY(!tagId.isEmpty());

    QVERIFY2(store.setTagColor(tagId, 6, &error), qPrintable(error));
    tag = tagByName(store.knowledgeForPath(path).value(QStringLiteral("tags")).toList(),
                    QStringLiteral("focus"));
    QCOMPARE(tag.value(QStringLiteral("color_slot")).toInt(), 6);

    QVERIFY(!store.setTagColor(tagId, 8, &error));
    QVERIFY(!store.setTagColor(tagId, -1, &error));
    QVERIFY(!store.setTagColor(QStringLiteral("no-such-tag"), 1, &error));
    QVERIFY(!store.setTag(id, QStringLiteral("focus"), 8, &error));
    QVERIFY(!error.isEmpty());
    QVERIFY(!store.setTag(id, QString(), -1, &error));
    QVERIFY(!store.setTag(id, QStringLiteral("   "), -1, &error));
}

void TestKnowledgeStore::exactlyOneValueIsEnforced()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    KnowledgeStore store(dir.filePath(QStringLiteral("knowledge.sqlite")));
    QString error;
    QVERIFY2(store.open(&error), qPrintable(error));

    QVERIFY2(store.defineProperty(QStringLiteral("status"), QStringLiteral("Status"),
                                  QStringLiteral("enum"),
                                  {QVariantMap({{QStringLiteral("value"), QStringLiteral("todo")},
                                                {QStringLiteral("label"), QStringLiteral("Todo")}})},
                                  &error),
             qPrintable(error));
    const QString id = store.fileIdForPath(dir.filePath(QStringLiteral("file.txt")), &error);
    QVERIFY2(store.setValue(id, QStringLiteral("status"), QStringLiteral("todo"), &error),
             qPrintable(error));

    RawConnection raw(store.databasePath());
    QVERIFY(raw.open(&error));
    bool ok = false;
    const QString propertyId =
        raw.scalar(QStringLiteral("SELECT property_id FROM property_definitions WHERE key='status'"),
                   {}, &ok)
            .toString();
    QVERIFY(ok);
    QVERIFY(!propertyId.isEmpty());

    // Both value columns set, and no value column set, must both violate the
    // exactly-one-value CHECK.
    QVERIFY(!raw.exec(QStringLiteral("INSERT INTO file_values "
                                     "(file_id, property_id, value_text, value_number, updated_ms) "
                                     "VALUES (?, ?, 'todo', 1, 0)"),
                      {id, propertyId}, &error));
    QVERIFY(!raw.exec(QStringLiteral("UPDATE file_values SET value_text = NULL "
                                     "WHERE file_id = ? AND property_id = ?"),
                      {id, propertyId}, &error));
}

void TestKnowledgeStore::setValueValidatesPropertyTypes()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    KnowledgeStore store(dir.filePath(QStringLiteral("knowledge.sqlite")));
    QString error;
    QVERIFY2(store.open(&error), qPrintable(error));

    QVERIFY2(store.defineProperty(QStringLiteral("status"), QStringLiteral("Status"),
                                  QStringLiteral("enum"),
                                  {QVariantMap({{QStringLiteral("value"), QStringLiteral("todo")},
                                                {QStringLiteral("label"), QStringLiteral("Todo")}})},
                                  &error),
             qPrintable(error));
    QVERIFY2(store.defineProperty(QStringLiteral("score"), QStringLiteral("Score"),
                                  QStringLiteral("number"), {}, &error),
             qPrintable(error));
    QVERIFY2(store.defineProperty(QStringLiteral("done"), QStringLiteral("Done"),
                                  QStringLiteral("boolean"), {}, &error),
             qPrintable(error));
    QVERIFY2(store.defineProperty(QStringLiteral("due"), QStringLiteral("Due"),
                                  QStringLiteral("date"), {}, &error),
             qPrintable(error));
    QVERIFY2(store.defineProperty(QStringLiteral("note"), QStringLiteral("Note"),
                                  QStringLiteral("text"), {}, &error),
             qPrintable(error));

    const QString path = dir.filePath(QStringLiteral("file.txt"));
    const QString id = store.fileIdForPath(path, &error);
    QVERIFY2(store.setValue(id, QStringLiteral("status"), QStringLiteral("todo"), &error),
             qPrintable(error));
    QVERIFY2(store.setValue(id, QStringLiteral("score"), 4.5, &error), qPrintable(error));
    QVERIFY2(store.setValue(id, QStringLiteral("done"), true, &error), qPrintable(error));
    QVERIFY2(store.setValue(id, QStringLiteral("due"), QDate(2026, 12, 5), &error),
             qPrintable(error));
    QVERIFY2(store.setValue(id, QStringLiteral("note"), QStringLiteral("hello"), &error),
             qPrintable(error));

    QVariantMap values = store.knowledgeForPath(path).value(QStringLiteral("values")).toMap();
    QCOMPARE(values.value(QStringLiteral("status")).toString(), QStringLiteral("todo"));
    QCOMPARE(values.value(QStringLiteral("score")).toDouble(), 4.5);
    QCOMPARE(values.value(QStringLiteral("done")).toBool(), true);
    QCOMPARE(values.value(QStringLiteral("due")).toString(), QStringLiteral("2026-12-05"));
    QCOMPARE(values.value(QStringLiteral("note")).toString(), QStringLiteral("hello"));

    QVERIFY(!store.setValue(id, QStringLiteral("status"), QStringLiteral("nope"), &error));
    QVERIFY(!store.setValue(id, QStringLiteral("score"), QStringLiteral("not a number"), &error));
    QVERIFY(!store.setValue(id, QStringLiteral("done"), 2, &error));
    QVERIFY(!store.setValue(id, QStringLiteral("due"), QStringLiteral("05/12/2026"), &error));
    QVERIFY(!store.setValue(id, QStringLiteral("note"), 42, &error));
    QVERIFY(!store.setValue(id, QStringLiteral("unknown"), QStringLiteral("x"), &error));

    values = store.knowledgeForPath(path).value(QStringLiteral("values")).toMap();
    QCOMPARE(values.value(QStringLiteral("status")).toString(), QStringLiteral("todo"));
    QCOMPARE(values.value(QStringLiteral("score")).toDouble(), 4.5);
    QCOMPARE(values.value(QStringLiteral("done")).toBool(), true);
    QCOMPARE(values.value(QStringLiteral("due")).toString(), QStringLiteral("2026-12-05"));
    QCOMPARE(values.value(QStringLiteral("note")).toString(), QStringLiteral("hello"));

    // An invalid QVariant clears the value.
    QVERIFY2(store.setValue(id, QStringLiteral("note"), QVariant(), &error), qPrintable(error));
    QVERIFY(!store.knowledgeForPath(path)
                 .value(QStringLiteral("values"))
                 .toMap()
                 .contains(QStringLiteral("note")));
}

void TestKnowledgeStore::propertyDefinitionsAreUpsertedAndTyped()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    KnowledgeStore store(dir.filePath(QStringLiteral("knowledge.sqlite")));
    QString error;
    QVERIFY2(store.open(&error), qPrintable(error));

    QVERIFY2(store.defineProperty(QStringLiteral("status"), QStringLiteral("Status"),
                                  QStringLiteral("enum"),
                                  {QVariantMap({{QStringLiteral("value"), QStringLiteral("todo")},
                                                {QStringLiteral("label"), QStringLiteral("Todo")},
                                                {QStringLiteral("slot"), 2}})},
                                  &error),
             qPrintable(error));
    const QString id = store.fileIdForPath(dir.filePath(QStringLiteral("file.txt")), &error);
    QVERIFY2(store.setValue(id, QStringLiteral("status"), QStringLiteral("todo"), &error),
             qPrintable(error));

    // Redefining the same key updates the label and options, never duplicates.
    QVERIFY2(store.defineProperty(QStringLiteral("status"), QStringLiteral("State"),
                                  QStringLiteral("enum"),
                                  {QVariantMap({{QStringLiteral("value"), QStringLiteral("todo")},
                                                {QStringLiteral("label"), QStringLiteral("To do")}})},
                                  &error),
             qPrintable(error));
    bool ok = false;
    RawConnection raw(store.databasePath());
    QVERIFY(raw.open(&error));
    QCOMPARE(raw.scalar(QStringLiteral("SELECT COUNT(*) FROM property_definitions"), {}, &ok)
                 .toInt(),
             1);
    QVERIFY(ok);
    QCOMPARE(raw.scalar(QStringLiteral("SELECT label FROM property_definitions WHERE key='status'"),
                        {}, &ok)
                 .toString(),
             QStringLiteral("State"));
    QCOMPARE(store.knowledgeForPath(dir.filePath(QStringLiteral("file.txt")))
                 .value(QStringLiteral("values"))
                 .toMap()
                 .value(QStringLiteral("status"))
                 .toString(),
             QStringLiteral("todo"));

    // Stored options are {value, label, slot}, even when the caller omits a slot.
    const QString optionsJson =
        raw.scalar(QStringLiteral("SELECT options_json FROM property_definitions WHERE key='status'"),
                   {}, &ok)
            .toString();
    QVERIFY(ok);
    const QJsonArray parsed = QJsonDocument::fromJson(optionsJson.toUtf8()).array();
    QCOMPARE(parsed.size(), 1);
    QVERIFY(parsed.at(0).toObject().contains(QStringLiteral("value")));
    QVERIFY(parsed.at(0).toObject().contains(QStringLiteral("label")));
    QVERIFY(parsed.at(0).toObject().contains(QStringLiteral("slot")));
    QVERIFY(parsed.at(0).toObject().value(QStringLiteral("slot")).toInt() >= 0);

    QVERIFY(!store.defineProperty(QString(), QStringLiteral("Broken"), QStringLiteral("text"),
                                  {}, &error));
    QVERIFY(!store.defineProperty(QStringLiteral("bad"), QStringLiteral("Bad"),
                                  QStringLiteral("json"), {}, &error));
    QVERIFY(!store.defineProperty(QStringLiteral("empty_enum"), QStringLiteral("Empty"),
                                  QStringLiteral("enum"), {}, &error));
    QVERIFY(!store.defineProperty(
        QStringLiteral("bad_enum"), QStringLiteral("Bad enum"), QStringLiteral("enum"),
        {QVariantMap({{QStringLiteral("label"), QStringLiteral("No value")}})}, &error));
    QVERIFY(!error.isEmpty());

    // Changing a type while values exist would orphan value columns.
    QVERIFY(!store.defineProperty(QStringLiteral("status"), QStringLiteral("State"),
                                  QStringLiteral("text"), {}, &error));
    QVERIFY(!error.isEmpty());

    QVERIFY2(store.removeProperty(QStringLiteral("status"), &error), qPrintable(error));
    QVERIFY(!store.knowledgeForPath(dir.filePath(QStringLiteral("file.txt")))
                 .value(QStringLiteral("values"))
                 .toMap()
                 .contains(QStringLiteral("status")));
    QVERIFY(!store.removeProperty(QStringLiteral("no-such-property"), &error));
}

void TestKnowledgeStore::propertyDefinitionsSurviveCloseAndReopen()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dbPath = dir.filePath(QStringLiteral("knowledge.sqlite"));
    KnowledgeStore store(dbPath);
    QString error;
    QVERIFY2(store.open(&error), qPrintable(error));
    QVERIFY2(store.defineProperty(QStringLiteral("zeta"), QStringLiteral("Zeta"),
                                  QStringLiteral("text"), {}, &error), qPrintable(error));
    QVERIFY2(store.defineProperty(QStringLiteral("alpha"), QStringLiteral("Alpha"),
                                  QStringLiteral("enum"),
                                  {QVariantMap({{QStringLiteral("value"), QStringLiteral("one")},
                                                {QStringLiteral("label"), QStringLiteral("One")},
                                                {QStringLiteral("slot"), 3}})},
                                  &error), qPrintable(error));

    QVariantList definitions = store.propertyDefinitions(&error);
    QVERIFY2(error.isEmpty(), qPrintable(error));
    QCOMPARE(definitions.size(), 2);
    QCOMPARE(definitions.at(0).toMap().value(QStringLiteral("key")).toString(),
             QStringLiteral("alpha"));
    QCOMPARE(definitions.at(0).toMap().value(QStringLiteral("value_type")).toString(),
             QStringLiteral("enum"));
    QCOMPARE(definitions.at(0).toMap().value(QStringLiteral("options")).toList().size(), 1);
    QVERIFY(definitions.at(0).toMap().value(QStringLiteral("searchable")).toBool());
    QVERIFY(!definitions.at(0).toMap().value(QStringLiteral("property_id")).toString().isEmpty());
    QCOMPARE(definitions.at(1).toMap().value(QStringLiteral("key")).toString(),
             QStringLiteral("zeta"));

    store.close();
    QVERIFY2(store.open(&error), qPrintable(error));
    definitions = store.propertyDefinitions(&error);
    QVERIFY2(error.isEmpty(), qPrintable(error));
    QCOMPARE(definitions.size(), 2);
    QCOMPARE(definitions.at(0).toMap().value(QStringLiteral("key")).toString(),
             QStringLiteral("alpha"));
    QCOMPARE(definitions.at(0).toMap().value(QStringLiteral("options")).toList().at(0).toMap()
                 .value(QStringLiteral("slot")).toInt(), 3);
}

void TestKnowledgeStore::deletingAFileCascadesValuesTagsAndPages()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    KnowledgeStore store(dir.filePath(QStringLiteral("knowledge.sqlite")));
    QString error;
    QVERIFY2(store.open(&error), qPrintable(error));

    QVERIFY2(store.defineProperty(QStringLiteral("note"), QStringLiteral("Note"),
                                  QStringLiteral("text"), {}, &error),
             qPrintable(error));
    const QString path = dir.filePath(QStringLiteral("file.txt"));
    const QString id = store.fileIdForPath(path, &error);
    QVERIFY2(store.setRating(id, 4, &error), qPrintable(error));
    QVERIFY2(store.setTag(id, QStringLiteral("tag"), -1, &error), qPrintable(error));
    QVERIFY2(store.setValue(id, QStringLiteral("note"), QStringLiteral("value"), &error),
             qPrintable(error));
    QVERIFY2(store.savePage(id, QStringLiteral("page"), &error), qPrintable(error));

    RawConnection raw(store.databasePath());
    QVERIFY(raw.open(&error));
    QVERIFY2(raw.exec(QStringLiteral("PRAGMA foreign_keys = ON"), {}, &error), qPrintable(error));
    QVERIFY2(raw.exec(QStringLiteral("DELETE FROM files WHERE file_id = ?"), {id}, &error),
             qPrintable(error));

    bool ok = false;
    QCOMPARE(raw.scalar(QStringLiteral("SELECT COUNT(*) FROM file_values WHERE file_id = ?"), {id},
                        &ok)
                 .toInt(),
             0);
    QVERIFY(ok);
    QCOMPARE(raw.scalar(QStringLiteral("SELECT COUNT(*) FROM file_tags WHERE file_id = ?"), {id},
                        &ok)
                 .toInt(),
             0);
    QVERIFY(ok);
    QCOMPARE(raw.scalar(QStringLiteral("SELECT COUNT(*) FROM pages WHERE file_id = ?"), {id}, &ok)
                 .toInt(),
             0);
    QVERIFY(ok);
    // Tag and property definitions are shared vocabulary: they survive.
    QCOMPARE(raw.scalar(QStringLiteral("SELECT COUNT(*) FROM tags"), {}, &ok).toInt(), 1);
    QVERIFY(ok);
    QCOMPARE(raw.scalar(QStringLiteral("SELECT COUNT(*) FROM property_definitions"), {}, &ok)
                 .toInt(),
             1);
    QVERIFY(ok);

    QVERIFY(!store.knowledgeForPath(path).value(QStringLiteral("known")).toBool());
    QCOMPARE(store.pageForFile(id), QString());
}

void TestKnowledgeStore::storeConnectionEnforcesForeignKeys()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    KnowledgeStore store(dir.filePath(QStringLiteral("knowledge.sqlite")));
    QString error;
    QVERIFY2(store.open(&error), qPrintable(error));

    // setTag has no pre-flight file lookup: only the store connection's own
    // PRAGMA foreign_keys can reject a file_tags row pointing at a missing
    // file. With foreign keys off this would silently succeed.
    QVERIFY(!store.setTag(QStringLiteral("no-such-file"), QStringLiteral("orphan"), -1,
                          &error));
    QVERIFY(!error.isEmpty());

    bool ok = false;
    RawConnection raw(store.databasePath());
    QVERIFY(raw.open(&error));
    QCOMPARE(raw.scalar(QStringLiteral("SELECT COUNT(*) FROM file_tags"), {}, &ok).toInt(), 0);
    QVERIFY(ok);
    // The tag row and the failed link were inserted in one transaction.
    QCOMPARE(raw.scalar(QStringLiteral("SELECT COUNT(*) FROM tags"), {}, &ok).toInt(), 0);
    QVERIFY(ok);
}

void TestKnowledgeStore::propertyOperatorMatrix()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    KnowledgeStore store(dir.filePath(QStringLiteral("knowledge.sqlite")));
    QString error;
    QVERIFY2(store.open(&error), qPrintable(error));

    QVERIFY2(store.defineProperty(QStringLiteral("text_prop"), QStringLiteral("Text"),
                                  QStringLiteral("text"), {}, &error),
             qPrintable(error));
    QVERIFY2(store.defineProperty(QStringLiteral("number_prop"), QStringLiteral("Number"),
                                  QStringLiteral("number"), {}, &error),
             qPrintable(error));
    QVERIFY2(store.defineProperty(QStringLiteral("boolean_prop"), QStringLiteral("Boolean"),
                                  QStringLiteral("boolean"), {}, &error),
             qPrintable(error));
    QVERIFY2(store.defineProperty(QStringLiteral("date_prop"), QStringLiteral("Date"),
                                  QStringLiteral("date"), {}, &error),
             qPrintable(error));
    QVERIFY2(store.defineProperty(
                 QStringLiteral("enum_prop"), QStringLiteral("Enum"), QStringLiteral("enum"),
                 {QVariantMap({{QStringLiteral("value"), QStringLiteral("alpha")},
                               {QStringLiteral("label"), QStringLiteral("Alpha")}}),
                  QVariantMap({{QStringLiteral("value"), QStringLiteral("beta")},
                               {QStringLiteral("label"), QStringLiteral("Beta")}})},
                 &error),
             qPrintable(error));

    const QDate today = QDate::currentDate();
    const QDate firstDate = today.addDays(-60);
    const QDate secondDate = today.addDays(-30);
    const QDate thirdDate = today.addDays(-10);
    const QDate tomorrow = today.addDays(1);

    struct Row
    {
        QString text;
        double number;
        bool boolean;
        QDate date;
        QString enumValue;
    };
    const QList<Row> rows = {
        {QStringLiteral("alpha"), 1, true, firstDate, QStringLiteral("alpha")},
        {QStringLiteral("beta"), 5, false, secondDate, QStringLiteral("beta")},
        {QStringLiteral("alphabet"), 10, true, thirdDate, QStringLiteral("alpha")},
        {},
        {QStringLiteral("gamma"), 15, false, tomorrow, QStringLiteral("beta")},
    };

    QStringList ids;
    for (int i = 0; i < rows.size(); ++i) {
        const QString id = store.fileIdForPath(dir.filePath(QStringLiteral("m%1.txt").arg(i + 1)),
                                               &error);
        QVERIFY(!id.isEmpty());
        ids.append(id);
        if (i == 3) // the empty row exercises is_empty for every type
            continue;
        QVERIFY2(store.setValue(id, QStringLiteral("text_prop"), rows[i].text, &error),
                 qPrintable(error));
        QVERIFY2(store.setValue(id, QStringLiteral("number_prop"), rows[i].number, &error),
                 qPrintable(error));
        QVERIFY2(store.setValue(id, QStringLiteral("boolean_prop"), rows[i].boolean, &error),
                 qPrintable(error));
        QVERIFY2(store.setValue(id, QStringLiteral("date_prop"), rows[i].date, &error),
                 qPrintable(error));
        QVERIFY2(store.setValue(id, QStringLiteral("enum_prop"), rows[i].enumValue, &error),
                 qPrintable(error));
    }

    const auto propertyClause = [](const QString &key, const QString &op,
                                   const QVariant &value = QVariant()) {
        QVariantMap clause = {{QStringLiteral("field"), QStringLiteral("property")},
                              {QStringLiteral("key"), key},
                              {QStringLiteral("op"), op}};
        if (value.isValid())
            clause.insert(QStringLiteral("value"), value);
        return clause;
    };
    const auto check = [&](const QString &label, const QVariantMap &clause,
                           const QStringList &expected) {
        QString queryError;
        const QVariantMap result = store.query(clause, 100, 0, &queryError);
        QVERIFY2(queryError.isEmpty(), qPrintable(label + QStringLiteral(": ") + queryError));
        QStringList actual;
        for (const QVariant &entry : result.value(QStringLiteral("rows")).toList())
            actual.append(entry.toMap().value(QStringLiteral("file_id")).toString());
        QCOMPARE(actual, expected);
        QCOMPARE(result.value(QStringLiteral("total")).toInt(), expected.size());
    };

    // Text: eq / ne / contains / starts_with / is_empty / is_set.
    check(QStringLiteral("text eq"), propertyClause(QStringLiteral("text_prop"),
                                                    QStringLiteral("eq"), QStringLiteral("alpha")),
          {ids[0]});
    check(QStringLiteral("text ne"), propertyClause(QStringLiteral("text_prop"),
                                                    QStringLiteral("ne"), QStringLiteral("alpha")),
          {ids[1], ids[2], ids[3], ids[4]});
    check(QStringLiteral("text contains"),
          propertyClause(QStringLiteral("text_prop"), QStringLiteral("contains"),
                         QStringLiteral("alpha")),
          {ids[0], ids[2]});
    check(QStringLiteral("text starts_with"),
          propertyClause(QStringLiteral("text_prop"), QStringLiteral("starts_with"),
                         QStringLiteral("alpha")),
          {ids[0], ids[2]});
    check(QStringLiteral("text is_empty"),
          propertyClause(QStringLiteral("text_prop"), QStringLiteral("is_empty")), {ids[3]});
    check(QStringLiteral("text is_set"),
          propertyClause(QStringLiteral("text_prop"), QStringLiteral("is_set")),
          {ids[0], ids[1], ids[2], ids[4]});

    // Number: eq / ne / gte / lte / gt / lt / is_empty / is_set.
    check(QStringLiteral("number eq"),
          propertyClause(QStringLiteral("number_prop"), QStringLiteral("eq"), 5), {ids[1]});
    check(QStringLiteral("number ne"),
          propertyClause(QStringLiteral("number_prop"), QStringLiteral("ne"), 5),
          {ids[0], ids[2], ids[3], ids[4]});
    check(QStringLiteral("number gte"),
          propertyClause(QStringLiteral("number_prop"), QStringLiteral("gte"), 5),
          {ids[1], ids[2], ids[4]});
    check(QStringLiteral("number lte"),
          propertyClause(QStringLiteral("number_prop"), QStringLiteral("lte"), 5),
          {ids[0], ids[1]});
    check(QStringLiteral("number gt"),
          propertyClause(QStringLiteral("number_prop"), QStringLiteral("gt"), 5),
          {ids[2], ids[4]});
    check(QStringLiteral("number lt"),
          propertyClause(QStringLiteral("number_prop"), QStringLiteral("lt"), 5), {ids[0]});
    check(QStringLiteral("number is_empty"),
          propertyClause(QStringLiteral("number_prop"), QStringLiteral("is_empty")), {ids[3]});
    check(QStringLiteral("number is_set"),
          propertyClause(QStringLiteral("number_prop"), QStringLiteral("is_set")),
          {ids[0], ids[1], ids[2], ids[4]});

    // Boolean: eq / ne / is_empty / is_set.
    check(QStringLiteral("boolean eq true"),
          propertyClause(QStringLiteral("boolean_prop"), QStringLiteral("eq"), true),
          {ids[0], ids[2]});
    check(QStringLiteral("boolean ne true"),
          propertyClause(QStringLiteral("boolean_prop"), QStringLiteral("ne"), true),
          {ids[1], ids[3], ids[4]});
    check(QStringLiteral("boolean eq false"),
          propertyClause(QStringLiteral("boolean_prop"), QStringLiteral("eq"), false),
          {ids[1], ids[4]});
    check(QStringLiteral("boolean is_empty"),
          propertyClause(QStringLiteral("boolean_prop"), QStringLiteral("is_empty")), {ids[3]});
    check(QStringLiteral("boolean is_set"),
          propertyClause(QStringLiteral("boolean_prop"), QStringLiteral("is_set")),
          {ids[0], ids[1], ids[2], ids[4]});

    // Date: eq / ne / before / after / within_days / is_empty / is_set.
    // "ne X" must mean "no row equals X", like every other type; it used to
    // return only the rows that did equal X.
    check(QStringLiteral("date eq"),
          propertyClause(QStringLiteral("date_prop"), QStringLiteral("eq"), secondDate),
          {ids[1]});
    check(QStringLiteral("date ne"),
          propertyClause(QStringLiteral("date_prop"), QStringLiteral("ne"), secondDate),
          {ids[0], ids[2], ids[3], ids[4]});
    check(QStringLiteral("date before"),
          propertyClause(QStringLiteral("date_prop"), QStringLiteral("before"), secondDate),
          {ids[0]});
    check(QStringLiteral("date after"),
          propertyClause(QStringLiteral("date_prop"), QStringLiteral("after"), secondDate),
          {ids[2], ids[4]});
    check(QStringLiteral("date within_days"),
          propertyClause(QStringLiteral("date_prop"), QStringLiteral("within_days"), 3),
          {ids[4]});
    check(QStringLiteral("date is_empty"),
          propertyClause(QStringLiteral("date_prop"), QStringLiteral("is_empty")), {ids[3]});
    check(QStringLiteral("date is_set"),
          propertyClause(QStringLiteral("date_prop"), QStringLiteral("is_set")),
          {ids[0], ids[1], ids[2], ids[4]});

    // Enum: eq / ne / is_empty / is_set.
    check(QStringLiteral("enum eq"),
          propertyClause(QStringLiteral("enum_prop"), QStringLiteral("eq"),
                         QStringLiteral("alpha")),
          {ids[0], ids[2]});
    check(QStringLiteral("enum ne"),
          propertyClause(QStringLiteral("enum_prop"), QStringLiteral("ne"),
                         QStringLiteral("alpha")),
          {ids[1], ids[3], ids[4]});
    check(QStringLiteral("enum is_empty"),
          propertyClause(QStringLiteral("enum_prop"), QStringLiteral("is_empty")), {ids[3]});
    check(QStringLiteral("enum is_set"),
          propertyClause(QStringLiteral("enum_prop"), QStringLiteral("is_set")),
          {ids[0], ids[1], ids[2], ids[4]});
}

void TestKnowledgeStore::markdownRoundTripsUtf8AndLargeText()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    KnowledgeStore store(dir.filePath(QStringLiteral("knowledge.sqlite")));
    QString error;
    QVERIFY2(store.open(&error), qPrintable(error));

    const QString path = dir.filePath(QStringLiteral("doc.md"));
    const QString id = store.fileIdForPath(path, &error);
    QString markdown = QStringLiteral("# Título\n\nEmoji: 🦊 · dash — quote “x”\n\n");
    markdown += QStringLiteral("line with a backslash \\ and a tab\there\r\n");
    for (int i = 0; i < 4000; ++i)
        markdown += QStringLiteral("paragraph %1 with `code` and [link](https://example.com)\n").arg(i);

    QVERIFY2(store.savePage(id, markdown, &error), qPrintable(error));
    QCOMPARE(store.pageForFile(id), markdown);
    QCOMPARE(store.knowledgeForPath(path).value(QStringLiteral("pageCount")).toInt(), 1);

    QVERIFY2(store.savePage(id, QStringLiteral("shorter now"), &error), qPrintable(error));
    QCOMPARE(store.pageForFile(id), QStringLiteral("shorter now"));
    QCOMPARE(store.knowledgeForPath(path).value(QStringLiteral("pageCount")).toInt(), 1);

    QVERIFY(!store.savePage(QStringLiteral("no-such-file"), QStringLiteral("x"), &error));
    QVERIFY(!error.isEmpty());
    QVERIFY(store.pageForFile(QStringLiteral("no-such-file")).isEmpty());
}

void TestKnowledgeStore::pageUpsertKeepsOnePagePerFile()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    KnowledgeStore store(dir.filePath(QStringLiteral("knowledge.sqlite")));
    QString error;
    QVERIFY2(store.open(&error), qPrintable(error));

    const QString first = store.fileIdForPath(dir.filePath(QStringLiteral("one.txt")), &error);
    const QString second = store.fileIdForPath(dir.filePath(QStringLiteral("two.txt")), &error);
    QVERIFY2(store.savePage(first, QStringLiteral("one"), &error), qPrintable(error));
    QVERIFY2(store.savePage(first, QStringLiteral("one updated"), &error), qPrintable(error));
    QVERIFY2(store.savePage(second, QStringLiteral("two"), &error), qPrintable(error));

    bool ok = false;
    RawConnection raw(store.databasePath());
    QVERIFY(raw.open(&error));
    QCOMPARE(raw.scalar(QStringLiteral("SELECT COUNT(*) FROM pages"), {}, &ok).toInt(), 2);
    QVERIFY(ok);
    QCOMPARE(raw.scalar(QStringLiteral("SELECT COUNT(*) FROM pages WHERE file_id = ?"), {first}, &ok)
                 .toInt(),
             1);
    QVERIFY(ok);
}

void TestKnowledgeStore::savedViewsRoundTrip()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    KnowledgeStore store(dir.filePath(QStringLiteral("knowledge.sqlite")));
    QString error;
    QVERIFY2(store.open(&error), qPrintable(error));

    QVERIFY2(store.defineProperty(QStringLiteral("status"), QStringLiteral("Status"),
                                  QStringLiteral("text"), {}, &error),
             qPrintable(error));
    const QVariantMap view = {
        {QStringLiteral("name"), QStringLiteral("To review")},
        {QStringLiteral("view_type"), QStringLiteral("board")},
        {QStringLiteral("query"),
         QVariantMap({{QStringLiteral("version"), 1},
                      {QStringLiteral("all"),
                       QVariantList({QVariantMap(
                           {{QStringLiteral("field"), QStringLiteral("rating")},
                            {QStringLiteral("op"), QStringLiteral("gte")},
                            {QStringLiteral("value"), 3}})})}})},
        {QStringLiteral("presentation"),
         QVariantMap({{QStringLiteral("groupBy"), QStringLiteral("status")}})},
        {QStringLiteral("sort_order"), 2},
    };
    QVERIFY2(store.saveView(view, &error), qPrintable(error));

    QVariantList views = store.savedViews(&error);
    QVERIFY2(error.isEmpty(), qPrintable(error));
    QCOMPARE(views.size(), 1);
    QVariantMap saved = views.value(0).toMap();
    QVERIFY(!saved.value(QStringLiteral("view_id")).toString().isEmpty());
    QCOMPARE(saved.value(QStringLiteral("name")).toString(), QStringLiteral("To review"));
    QCOMPARE(saved.value(QStringLiteral("view_type")).toString(), QStringLiteral("board"));
    QCOMPARE(saved.value(QStringLiteral("sort_order")).toInt(), 2);
    QCOMPARE(saved.value(QStringLiteral("query"))
                 .toMap()
                 .value(QStringLiteral("version"))
                 .toInt(),
             1);
    QCOMPARE(saved.value(QStringLiteral("presentation"))
                 .toMap()
                 .value(QStringLiteral("groupBy"))
                 .toString(),
             QStringLiteral("status"));
    const QString viewId = saved.value(QStringLiteral("view_id")).toString();

    QVariantMap update = view;
    update.insert(QStringLiteral("view_id"), viewId);
    update.insert(QStringLiteral("name"), QStringLiteral("Review queue"));
    update.insert(QStringLiteral("sort_order"), 1);
    QVERIFY2(store.saveView(update, &error), qPrintable(error));
    views = store.savedViews();
    QCOMPARE(views.size(), 1);
    QCOMPARE(views.value(0).toMap().value(QStringLiteral("name")).toString(),
             QStringLiteral("Review queue"));
    QCOMPARE(views.value(0).toMap().value(QStringLiteral("sort_order")).toInt(), 1);

    QVariantMap invalid = view;
    invalid.insert(QStringLiteral("view_type"), QStringLiteral("timeline"));
    QVERIFY(!store.saveView(invalid, &error));
    QVERIFY(!error.isEmpty());
    QVariantMap noName = view;
    noName.insert(QStringLiteral("name"), QString());
    QVERIFY(!store.saveView(noName, &error));
    QVariantMap badQuery = view;
    badQuery.insert(QStringLiteral("query"),
                    QVariantMap({{QStringLiteral("version"), 1},
                                 {QStringLiteral("all"),
                                  QVariantList({QVariantMap(
                                      {{QStringLiteral("field"), QStringLiteral("password")},
                                       {QStringLiteral("op"), QStringLiteral("eq")},
                                       {QStringLiteral("value"), QStringLiteral("x")}})})}}));
    QVERIFY(!store.saveView(badQuery, &error));

    QVERIFY2(store.removeView(viewId, &error), qPrintable(error));
    QVERIFY(store.savedViews().isEmpty());
    QVERIFY(!store.removeView(viewId, &error));
}

void TestKnowledgeStore::secondConnectionBusyIsRetryable()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    KnowledgeStore store(dir.filePath(QStringLiteral("knowledge.sqlite")));
    QString error;
    QVERIFY2(store.open(&error), qPrintable(error));

    const QString id = store.fileIdForPath(dir.filePath(QStringLiteral("busy.txt")), &error);
    QVERIFY2(store.setRating(id, 1, &error), qPrintable(error));

    const QString connectionName =
        QStringLiteral("busy-%1").arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
    {
        QSqlDatabase other = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), connectionName);
        other.setDatabaseName(store.databasePath());
        QVERIFY2(other.open(), qPrintable(other.lastError().text()));
        QSqlQuery query(other);
        QVERIFY2(query.exec(QStringLiteral("BEGIN IMMEDIATE")), qPrintable(query.lastError().text()));
        QVERIFY2(query.exec(QStringLiteral("UPDATE saved_views SET name = name")),
                 qPrintable(query.lastError().text()));

        QString busyError;
        QVERIFY(!store.setRating(id, 4, &busyError));
        QVERIFY(!busyError.isEmpty());
        QVERIFY2(KnowledgeStore::isRetryableError(busyError), qPrintable(busyError));

        QVERIFY2(query.exec(QStringLiteral("ROLLBACK")), qPrintable(query.lastError().text()));
        QVERIFY2(store.setRating(id, 4, &error), qPrintable(error));
        other.close();
    }
    QSqlDatabase::removeDatabase(connectionName);
    QCOMPARE(store.knowledgeForPath(dir.filePath(QStringLiteral("busy.txt")))
                 .value(QStringLiteral("rating"))
                 .toInt(),
             4);
}

void TestKnowledgeStore::queryFiltersPaginatesAndCounts()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    KnowledgeStore store(dir.filePath(QStringLiteral("knowledge.sqlite")));
    QString error;
    QVERIFY2(store.open(&error), qPrintable(error));

    QVERIFY2(store.defineProperty(QStringLiteral("status"), QStringLiteral("Status"),
                                  QStringLiteral("enum"),
                                  {QVariantMap({{QStringLiteral("value"), QStringLiteral("todo")},
                                                {QStringLiteral("label"), QStringLiteral("Todo")}}),
                                   QVariantMap({{QStringLiteral("value"), QStringLiteral("done")},
                                                {QStringLiteral("label"), QStringLiteral("Done")}})},
                                  &error),
             qPrintable(error));
    QVERIFY2(store.defineProperty(QStringLiteral("note"), QStringLiteral("Note"),
                                  QStringLiteral("text"), {}, &error),
             qPrintable(error));

    QStringList ids;
    for (int i = 1; i <= 5; ++i) {
        const QString path = dir.filePath(QStringLiteral("f%1.txt").arg(i));
        const QString id = store.fileIdForPath(path, &error);
        QVERIFY(!id.isEmpty());
        ids.append(id);
        QVERIFY2(store.setRating(id, i, &error), qPrintable(error));
    }
    QVERIFY2(store.setTag(ids[0], QStringLiteral("alpha"), -1, &error), qPrintable(error));
    QVERIFY2(store.setTag(ids[0], QStringLiteral("beta"), -1, &error), qPrintable(error));
    QVERIFY2(store.setTag(ids[1], QStringLiteral("alpha"), -1, &error), qPrintable(error));
    QVERIFY2(store.setTag(ids[2], QStringLiteral("beta"), -1, &error), qPrintable(error));
    QVERIFY2(store.setTag(ids[4], QStringLiteral("Gamma"), -1, &error), qPrintable(error));
    QVERIFY2(store.setValue(ids[0], QStringLiteral("status"), QStringLiteral("todo"), &error),
             qPrintable(error));
    QVERIFY2(store.setValue(ids[1], QStringLiteral("status"), QStringLiteral("done"), &error),
             qPrintable(error));
    QVERIFY2(store.setValue(ids[2], QStringLiteral("status"), QStringLiteral("todo"), &error),
             qPrintable(error));
    QVERIFY2(store.savePage(ids[0], QStringLiteral("page"), &error), qPrintable(error));
    QVERIFY2(store.markMissing(ids[4], true, &error), qPrintable(error));

    auto run = [&](const QVariantMap &ast, int limit, int offset) {
        return store.query(ast, limit, offset, &error);
    };
    auto clause = [](const QString &field, const QString &op, const QVariant &value) {
        return QVariantMap({{QStringLiteral("field"), field},
                            {QStringLiteral("op"), op},
                            {QStringLiteral("value"), value}});
    };

    QVariantMap result = run(QVariantMap(), 10, 0);
    QVERIFY2(error.isEmpty(), qPrintable(error));
    QVERIFY(result.value(QStringLiteral("error")).toString().isEmpty());
    QCOMPARE(result.value(QStringLiteral("total")).toInt(), 5);
    QCOMPARE(result.value(QStringLiteral("rows")).toList().size(), 5);

    // The QML folder-scope wrapper omits an empty user query. The resulting
    // one-clause prefix AST must return every known file in that folder.
    const QVariantMap emptyFolderScope{{QStringLiteral("version"), 1},
        {QStringLiteral("all"), QVariantList{QVariantMap{
            {QStringLiteral("field"), QStringLiteral("path")},
            {QStringLiteral("op"), QStringLiteral("prefix")},
            {QStringLiteral("value"), dir.path() + QStringLiteral("/")}}}}};
    result = run(emptyFolderScope, 10, 0);
    QVERIFY2(error.isEmpty(), qPrintable(error));
    QCOMPARE(result.value(QStringLiteral("total")).toInt(), 5);
    QCOMPARE(result.value(QStringLiteral("rows")).toList().size(), 5);
    const QVariantMap firstRow = result.value(QStringLiteral("rows")).toList().value(0).toMap();
    QCOMPARE(firstRow.value(QStringLiteral("file_id")).toString(), ids[0]);
    QCOMPARE(firstRow.value(QStringLiteral("path")).toString(),
             dir.filePath(QStringLiteral("f1.txt")));
    QVERIFY(firstRow.contains(QStringLiteral("tags")));
    QVERIFY(firstRow.contains(QStringLiteral("tag_names")));
    QVERIFY(firstRow.contains(QStringLiteral("rating")));
    QVERIFY(firstRow.contains(QStringLiteral("values")));
    QCOMPARE(firstRow.value(QStringLiteral("page_count")).toInt(), 1);
    QCOMPARE(firstRow.value(QStringLiteral("status")).toString(), QStringLiteral("todo"));

    // Paging is stable on path_key.
    result = run(QVariantMap(), 2, 1);
    QCOMPARE(result.value(QStringLiteral("total")).toInt(), 5);
    QCOMPARE(result.value(QStringLiteral("rows")).toList().size(), 2);
    QCOMPARE(result.value(QStringLiteral("rows"))
                 .toList()
                 .value(0)
                 .toMap()
                 .value(QStringLiteral("file_id"))
                 .toString(),
             ids[1]);

    result = run(clause(QStringLiteral("rating"), QStringLiteral("gte"), 4), 10, 0);
    QCOMPARE(result.value(QStringLiteral("total")).toInt(), 2);
    QCOMPARE(result.value(QStringLiteral("rows"))
                 .toList()
                 .value(1)
                 .toMap()
                 .value(QStringLiteral("rating"))
                 .toInt(),
             5);

    result = run(clause(QStringLiteral("tag"), QStringLiteral("has_any"),
                        QStringList({QStringLiteral("alpha"), QStringLiteral("beta")})),
                 10, 0);
    QCOMPARE(result.value(QStringLiteral("total")).toInt(), 3);
    result = run(clause(QStringLiteral("tag"), QStringLiteral("has_all"),
                        QStringList({QStringLiteral("alpha"), QStringLiteral("beta")})),
                 10, 0);
    QCOMPARE(result.value(QStringLiteral("total")).toInt(), 1);
    QCOMPARE(result.value(QStringLiteral("rows")).toList().value(0).toMap()
                 .value(QStringLiteral("file_id")).toString(),
             ids[0]);
    result = run(clause(QStringLiteral("tag"), QStringLiteral("has_none"),
                        QStringLiteral("alpha")),
                 10, 0);
    QCOMPARE(result.value(QStringLiteral("total")).toInt(), 3);

    result = run(QVariantMap({{QStringLiteral("field"), QStringLiteral("property")},
                              {QStringLiteral("key"), QStringLiteral("status")},
                              {QStringLiteral("op"), QStringLiteral("eq")},
                              {QStringLiteral("value"), QStringLiteral("done")}}),
                 10, 0);
    QCOMPARE(result.value(QStringLiteral("total")).toInt(), 1);
    QCOMPARE(result.value(QStringLiteral("rows")).toList().value(0).toMap()
                 .value(QStringLiteral("file_id")).toString(),
             ids[1]);

    result = run(QVariantMap({{QStringLiteral("field"), QStringLiteral("property")},
                              {QStringLiteral("key"), QStringLiteral("status")},
                              {QStringLiteral("op"), QStringLiteral("is_empty")}}),
                 10, 0);
    QCOMPARE(result.value(QStringLiteral("total")).toInt(), 2);

    result = run(QVariantMap({{QStringLiteral("field"), QStringLiteral("page")},
                              {QStringLiteral("op"), QStringLiteral("has")}}),
                 10, 0);
    QCOMPARE(result.value(QStringLiteral("total")).toInt(), 1);

    result = run(QVariantMap({{QStringLiteral("field"), QStringLiteral("missing")},
                              {QStringLiteral("op"), QStringLiteral("eq")},
                              {QStringLiteral("value"), true}}),
                 10, 0);
    QCOMPARE(result.value(QStringLiteral("total")).toInt(), 1);
    QCOMPARE(result.value(QStringLiteral("rows")).toList().value(0).toMap()
                 .value(QStringLiteral("file_id")).toString(),
             ids[4]);

    // Groups: all/any.
    const QVariantMap gammaOrTodo = {
        {QStringLiteral("any"),
         QVariantList({clause(QStringLiteral("tag"), QStringLiteral("has_any"),
                              QStringLiteral("gamma")),
                       QVariantMap({{QStringLiteral("field"), QStringLiteral("property")},
                                    {QStringLiteral("key"), QStringLiteral("status")},
                                    {QStringLiteral("op"), QStringLiteral("eq")},
                                    {QStringLiteral("value"), QStringLiteral("todo")}})})},
    };
    const QVariantMap group = {
        {QStringLiteral("version"), 1},
        {QStringLiteral("all"),
         QVariantList({clause(QStringLiteral("rating"), QStringLiteral("gte"), 2),
                       gammaOrTodo})},
    };
    result = run(group, 10, 0);
    QVERIFY2(error.isEmpty(), qPrintable(error));
    // rating >= 2 keeps f2..f5; of those, f3 has status todo and f5 has tag gamma.
    QCOMPARE(result.value(QStringLiteral("total")).toInt(), 2);

    result = store.query(QVariantMap(), -1, 0, &error);
    QVERIFY(!error.isEmpty());
    QVERIFY(result.value(QStringLiteral("rows")).toList().isEmpty());
    QVERIFY(!result.value(QStringLiteral("error")).toString().isEmpty());
}

void TestKnowledgeStore::queryRejectsUnknownFieldsAndBindsInjectionStrings()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    KnowledgeStore store(dir.filePath(QStringLiteral("knowledge.sqlite")));
    QString error;
    QVERIFY2(store.open(&error), qPrintable(error));

    const QString id = store.fileIdForPath(dir.filePath(QStringLiteral("safe.txt")), &error);
    QVERIFY2(store.setTag(id, QStringLiteral("ordinary"), -1, &error), qPrintable(error));
    QVERIFY2(store.defineProperty(QStringLiteral("note"), QStringLiteral("Note"),
                                  QStringLiteral("text"), {}, &error),
             qPrintable(error));
    const QString injection = QStringLiteral("x' OR 1=1 --");
    QVERIFY2(store.setValue(id, QStringLiteral("note"), injection, &error), qPrintable(error));

    // The injection string is bound as a tag name and matches nothing.
    QVariantMap result = store.query(
        QVariantMap({{QStringLiteral("field"), QStringLiteral("tag")},
                     {QStringLiteral("op"), QStringLiteral("has_any")},
                     {QStringLiteral("value"), injection}}),
        10, 0, &error);
    QVERIFY2(error.isEmpty(), qPrintable(error));
    QCOMPARE(result.value(QStringLiteral("total")).toInt(), 0);

    // As a property value it matches exactly its own row, never the whole table.
    result = store.query(QVariantMap({{QStringLiteral("field"), QStringLiteral("property")},
                                      {QStringLiteral("key"), QStringLiteral("note")},
                                      {QStringLiteral("op"), QStringLiteral("eq")},
                                      {QStringLiteral("value"), injection}}),
                         10, 0, &error);
    QVERIFY2(error.isEmpty(), qPrintable(error));
    QCOMPARE(result.value(QStringLiteral("total")).toInt(), 1);

    // A table name or SQL fragment is never accepted as a field.
    result = store.query(QVariantMap({{QStringLiteral("field"), QStringLiteral("files; DROP TABLE files")},
                                      {QStringLiteral("op"), QStringLiteral("eq")},
                                      {QStringLiteral("value"), 1}}),
                         10, 0, &error);
    QVERIFY(!error.isEmpty());
    QVERIFY(result.value(QStringLiteral("rows")).toList().isEmpty());
    QVERIFY(tableNames(store.databasePath()).contains(QStringLiteral("files")));

    result = store.query(QVariantMap({{QStringLiteral("field"), QStringLiteral("rating")},
                                      {QStringLiteral("op"), QStringLiteral("between")},
                                      {QStringLiteral("value"), 1}}),
                         10, 0, &error);
    QVERIFY(!error.isEmpty());
    QVERIFY(result.value(QStringLiteral("rows")).toList().isEmpty());

    result = store.query(QVariantMap({{QStringLiteral("field"), QStringLiteral("rating")},
                                      {QStringLiteral("op"), QStringLiteral("eq")},
                                      {QStringLiteral("value"), 9}}),
                         10, 0, &error);
    QVERIFY(!error.isEmpty());
    QVERIFY(result.value(QStringLiteral("rows")).toList().isEmpty());

    result = store.query(QVariantMap({{QStringLiteral("field"), QStringLiteral("property")},
                                      {QStringLiteral("key"), QStringLiteral("note")},
                                      {QStringLiteral("op"), QStringLiteral("eq")},
                                      {QStringLiteral("value"), 42}}),
                         10, 0, &error);
    QVERIFY(!error.isEmpty());
    QVERIFY(result.value(QStringLiteral("rows")).toList().isEmpty());

    // Nesting beyond the supported depth is rejected instead of recursing away.
    QVariantMap deep = {{QStringLiteral("field"), QStringLiteral("rating")},
                        {QStringLiteral("op"), QStringLiteral("gte")},
                        {QStringLiteral("value"), 0}};
    for (int i = 0; i < 20; ++i)
        deep = QVariantMap({{QStringLiteral("all"), QVariantList({deep})}});
    result = store.query(deep, 10, 0, &error);
    QVERIFY(!error.isEmpty());
    QVERIFY(result.value(QStringLiteral("rows")).toList().isEmpty());
}

void TestKnowledgeStore::callsFromAnotherThreadFailSoft()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    KnowledgeStore store(dir.filePath(QStringLiteral("knowledge.sqlite")));
    QString error;
    QVERIFY2(store.open(&error), qPrintable(error));
    const QString id = store.fileIdForPath(dir.filePath(QStringLiteral("thread.txt")), &error);

    bool ok = true;
    QString threadError;
    std::thread worker([&] { ok = store.setRating(id, 3, &threadError); });
    worker.join();

    QVERIFY(!ok);
    QVERIFY(!threadError.isEmpty());
    QVERIFY(threadError.contains(QStringLiteral("thread"), Qt::CaseInsensitive));
    QCOMPARE(store.knowledgeForPath(dir.filePath(QStringLiteral("thread.txt")))
                 .value(QStringLiteral("rating"))
                 .toInt(),
             0);
}

void TestKnowledgeStore::newRowsCaptureFileMetadata()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    KnowledgeStore store(dir.filePath(QStringLiteral("knowledge.sqlite")));
    QString error;
    QVERIFY2(store.open(&error), qPrintable(error));

    // A real PNG header so the mime sniff has something to read.
    const QString png = dir.filePath(QStringLiteral("shot.png"));
    {
        QFile f(png);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write(QByteArray::fromHex("89504e470d0a1a0a0000000d49484452"));
        f.write(QByteArray(64, '\0'));
    }
    const QString id = store.fileIdForPath(png, &error);   // the only production row creator
    QVERIFY2(!id.isEmpty(), qPrintable(error));

    // A row made by an older build (no metadata) is filled when touched again.
    const QString txt = dir.filePath(QStringLiteral("note.txt"));
    {
        QFile f(txt);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write("hello");
    }
    const QString oldId = store.fileIdForPath(txt, &error);
    QVERIFY(!oldId.isEmpty());
    {
        RawConnection raw(store.databasePath());
        QVERIFY(raw.open(&error));
        raw.exec(QStringLiteral("UPDATE files SET size_bytes = NULL, mtime_ms = NULL, mime_type = NULL WHERE file_id = ?"), {oldId});
    }
    QCOMPARE(store.fileIdForPath(txt, &error), oldId);

    const QVariantMap result = store.query(
        {{QStringLiteral("version"), 1},
         {QStringLiteral("all"), QVariantList{QVariantMap{{QStringLiteral("field"), QStringLiteral("path")},
                                                           {QStringLiteral("op"), QStringLiteral("prefix")},
                                                           {QStringLiteral("value"), KnowledgeStore::normalizePathKey(dir.path()) + QLatin1Char('/')}}}}},
        50, 0, &error);
    QVERIFY2(error.isEmpty(), qPrintable(error));
    QHash<QString, QVariantMap> byName;
    for (const QVariant &row : result.value(QStringLiteral("rows")).toList())
        byName.insert(QFileInfo(row.toMap().value(QStringLiteral("path")).toString()).fileName(), row.toMap());
    QCOMPARE(byName.size(), 2);
    const QVariantMap shot = byName.value(QStringLiteral("shot.png"));
    QCOMPARE(shot.value(QStringLiteral("mime_type")).toString(), QStringLiteral("image/png"));
    QCOMPARE(shot.value(QStringLiteral("size_bytes")).toLongLong(), QFileInfo(png).size());
    QCOMPARE(shot.value(QStringLiteral("mtime_ms")).toLongLong(),
             QFileInfo(png).lastModified().toMSecsSinceEpoch());
    const QVariantMap note = byName.value(QStringLiteral("note.txt"));
    QCOMPARE(note.value(QStringLiteral("mime_type")).toString(), QStringLiteral("text/plain"));
    QCOMPARE(note.value(QStringLiteral("size_bytes")).toLongLong(), 5);
    QVERIFY(note.value(QStringLiteral("mtime_ms")).toLongLong() > 0);
}

void TestKnowledgeStore::symlinkedFolderScopeMatchesCanonicalKeys()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    KnowledgeStore store(dir.filePath(QStringLiteral("knowledge.sqlite")));
    QString error;
    QVERIFY2(store.open(&error), qPrintable(error));
    QVERIFY(QDir(dir.path()).mkdir(QStringLiteral("real")));
    const QString link = dir.filePath(QStringLiteral("alias"));
    QVERIFY(QFile::link(dir.filePath(QStringLiteral("real")), link));
    const QString viaLink = link + QStringLiteral("/a.txt");
    {
        QFile f(viaLink);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write("a");
    }
    QVERIFY(!store.fileIdForPath(viaLink, &error).isEmpty());

    auto prefixQuery = [&](const QString &prefix) {
        return store.query({{QStringLiteral("version"), 1},
                            {QStringLiteral("all"), QVariantList{QVariantMap{
                                 {QStringLiteral("field"), QStringLiteral("path")},
                                 {QStringLiteral("op"), QStringLiteral("prefix")},
                                 {QStringLiteral("value"), prefix}}}}},
                           50, 0, &error).value(QStringLiteral("total")).toInt();
    };
    QCOMPARE(prefixQuery(link + QLatin1Char('/')), 0);       // the literal alias never matches
    QCOMPARE(prefixQuery(KnowledgeStore::normalizePathKey(link) + QLatin1Char('/')), 1);
}

void TestKnowledgeStore::backupCreatesConsistentCopy()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    KnowledgeStore store(dir.filePath(QStringLiteral("knowledge.sqlite")));
    QString error;
    QVERIFY2(store.open(&error), qPrintable(error));

    const QString note = dir.filePath(QStringLiteral("note.txt"));
    const QString fileId = store.fileIdForPath(note, &error);
    QVERIFY2(!fileId.isEmpty(), qPrintable(error));
    QVERIFY2(store.setRating(fileId, 5, &error), qPrintable(error));
    QVERIFY2(store.defineProperty(QStringLiteral("due"), QStringLiteral("Due"),
                                  QStringLiteral("date"), {}, &error), qPrintable(error));
    QVERIFY2(store.setValue(fileId, QStringLiteral("due"), QStringLiteral("2026-05-01"), &error),
             qPrintable(error));
    QVERIFY2(store.savePage(fileId, QStringLiteral("# Backed up"), &error), qPrintable(error));

    const QString backup = dir.filePath(QStringLiteral("backups/knowledge-20260101-120000.sqlite"));
    QVERIFY2(store.backupTo(backup, &error), qPrintable(error));
    QVERIFY(QFileInfo::exists(backup));
    QVERIFY(QFileInfo(backup).size() > 0);

    const QFile::Permissions dirPerms = QFileInfo(QFileInfo(backup).absolutePath()).permissions();
    QVERIFY(dirPerms.testFlag(QFileDevice::ReadOwner));
    QVERIFY(dirPerms.testFlag(QFileDevice::WriteOwner));
    QVERIFY(dirPerms.testFlag(QFileDevice::ExeOwner));
    QVERIFY(!dirPerms.testFlag(QFileDevice::ReadGroup));
    QVERIFY(!dirPerms.testFlag(QFileDevice::ReadOther));
    const QFile::Permissions filePerms = QFileInfo(backup).permissions();
    QVERIFY(filePerms.testFlag(QFileDevice::ReadOwner));
    QVERIFY(filePerms.testFlag(QFileDevice::WriteOwner));
    QVERIFY(!filePerms.testFlag(QFileDevice::ReadGroup));
    QVERIFY(!filePerms.testFlag(QFileDevice::ReadOther));

    RawConnection raw(backup);
    QVERIFY2(raw.open(&error), qPrintable(error));
    bool ok = false;
    QCOMPARE(raw.scalar(QStringLiteral("PRAGMA user_version"), {}, &ok).toInt(),
             KnowledgeStore::kSchemaVersion);
    QVERIFY(ok);
    QCOMPARE(raw.scalar(QStringLiteral("SELECT rating FROM files WHERE file_id = ?"), {fileId}, &ok).toInt(), 5);
    QVERIFY(ok);
    QCOMPARE(raw.scalar(QStringLiteral("SELECT body_markdown FROM pages WHERE file_id = ?"), {fileId}, &ok).toString(),
             QStringLiteral("# Backed up"));
    QVERIFY(ok);
    QCOMPARE(raw.scalar(QStringLiteral("SELECT value_date FROM file_values WHERE file_id = ?"), {fileId}, &ok).toString(),
             QStringLiteral("2026-05-01"));
    QVERIFY(ok);

    // The live store keeps working and a second backup cannot clobber the first.
    QVERIFY2(!store.backupTo(backup, &error), "an existing backup must not be overwritten");
    QVERIFY(!error.isEmpty());
    QCOMPARE(store.knowledgeForPath(note, &error).value(QStringLiteral("rating")).toInt(), 5);
    QVERIFY2(error.isEmpty(), qPrintable(error));
}

QTEST_GUILESS_MAIN(TestKnowledgeStore)
#include "tst_knowledgestore.moc"

// Upgrade/migration smoke tests for the knowledge layer (Task 10).
//
// These are deliberately separate from tst_knowledgestore's schema tests: they
// exercise the shapes a real upgrade sees on disk (fresh profile, empty v0
// database, a 0.7.1-style profile that only has settings/bookmarks, and a
// database written by a newer build) and never touch the user's real profile.

#include "services/knowledgestore.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QTemporaryDir>
#include <QTest>
#include <QUuid>

namespace {

// A plain connection used only to inspect or plant state under the store.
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

    QVariant scalar(const QString &sql, const QVariantList &binds = {}, bool *ok = nullptr)
    {
        QSqlQuery query(m_db);
        if (!query.prepare(sql)) {
            if (ok)
                *ok = false;
            return {};
        }
        for (const QVariant &bind : binds)
            query.addBindValue(bind);
        if (!query.exec() || !query.next()) {
            if (ok)
                *ok = false;
            return {};
        }
        if (ok)
            *ok = true;
        return query.value(0);
    }

private:
    QString m_name;
    QSqlDatabase m_db;
};

} // namespace

class TestKnowledgeMigration : public QObject
{
    Q_OBJECT

private slots:
    void freshProfileCreatesTheDatabase();
    void emptyVersionZeroDatabaseRollsForward();
    void existingProfileFilesAreUntouched();
    void futureVersionIsRefusedWithoutDataLoss();
};

void TestKnowledgeMigration::freshProfileCreatesTheDatabase()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    // A profile path whose parent does not exist yet: KnowledgeStore creates
    // the directory and the database on first open.
    const QString profile = dir.filePath(QStringLiteral("profile"));
    const QString dbPath = profile + QStringLiteral("/knowledge.sqlite");
    QVERIFY(!QFileInfo::exists(profile));

    KnowledgeStore store(dbPath);
    QString error;
    QVERIFY2(store.open(&error), qPrintable(error));
    QVERIFY(store.isOpen());
    QCOMPARE(store.userVersion(), KnowledgeStore::kSchemaVersion);
    QVERIFY(QFileInfo::exists(profile));
    QVERIFY(QFileInfo::exists(dbPath));

    RawConnection raw(dbPath);
    QVERIFY2(raw.open(&error), qPrintable(error));
    bool ok = false;
    const QVariant version = raw.scalar(QStringLiteral("PRAGMA user_version"), {}, &ok);
    QVERIFY(ok);
    QCOMPARE(version.toInt(), 1);

    for (const QString &table : {QStringLiteral("files"), QStringLiteral("tags"),
                                 QStringLiteral("file_tags"), QStringLiteral("file_values"),
                                 QStringLiteral("property_definitions"), QStringLiteral("pages"),
                                 QStringLiteral("saved_views")}) {
        const int count = raw.scalar(QStringLiteral("SELECT COUNT(*) FROM sqlite_master "
                                                    "WHERE type='table' AND name = ?"),
                                     {table}, &ok)
                              .toInt();
        QVERIFY2(ok, qPrintable(table));
        QCOMPARE(count, 1);
    }
}

void TestKnowledgeMigration::emptyVersionZeroDatabaseRollsForward()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dbPath = dir.filePath(QStringLiteral("knowledge.sqlite"));

    // A 0.7.1 profile may ship an empty file or an empty database; both are
    // user_version 0 and must roll forward without a backup prompt.
    {
        RawConnection raw(dbPath);
        QString error;
        QVERIFY2(raw.open(&error), qPrintable(error));
        // Force a write so the file really exists as a v0 database rather than
        // relying on sqlite3_open's create-on-connect behaviour.
        QVERIFY2(raw.exec(QStringLiteral("PRAGMA user_version = 0"), {}, &error),
                 qPrintable(error));
        bool ok = false;
        QCOMPARE(raw.scalar(QStringLiteral("PRAGMA user_version"), {}, &ok).toInt(), 0);
        QVERIFY(ok);
    }
    QVERIFY(QFileInfo(dbPath).exists());
    QVERIFY(QFileInfo(dbPath).size() > 0);

    KnowledgeStore store(dbPath);
    QString error;
    QVERIFY2(store.open(&error), qPrintable(error));
    QCOMPARE(store.userVersion(), 1);
    QVERIFY(!store.fileIdForPath(dir.filePath(QStringLiteral("note.md"))).isEmpty());
}

void TestKnowledgeMigration::existingProfileFilesAreUntouched()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString profile = dir.filePath(QStringLiteral("profile"));
    QVERIFY(QDir().mkpath(profile));

    const QByteArray settings = "{\"theme\":\"dark\",\"showHidden\":true}\n";
    const QByteArray bookmarks = "[\"/home/user/Documents\",\"/home/user/Pictures\"]\n";
    const QString settingsPath = profile + QStringLiteral("/settings.json");
    const QString bookmarksPath = profile + QStringLiteral("/bookmarks.json");
    for (const QPair<QString, QByteArray> &file :
         {qMakePair(settingsPath, settings), qMakePair(bookmarksPath, bookmarks)}) {
        QFile handle(file.first);
        QVERIFY(handle.open(QIODevice::WriteOnly));
        QCOMPARE(handle.write(file.second), static_cast<qint64>(file.second.size()));
    }
    const QDateTime settingsMtime = QFileInfo(settingsPath).lastModified();
    const QDateTime bookmarksMtime = QFileInfo(bookmarksPath).lastModified();

    const QString dbPath = profile + QStringLiteral("/knowledge.sqlite");
    QString fileId;
    {
        KnowledgeStore store(dbPath);
        QString error;
        QVERIFY2(store.open(&error), qPrintable(error));
        fileId = store.fileIdForPath(profile + QStringLiteral("/note.md"), &error);
        QVERIFY2(!fileId.isEmpty(), qPrintable(error));
    }

    // The knowledge database appeared next to them, and the old files kept
    // both their bytes and their timestamps.
    QVERIFY(QFileInfo::exists(dbPath));
    for (const QPair<QString, QByteArray> &file :
         {qMakePair(settingsPath, settings), qMakePair(bookmarksPath, bookmarks)}) {
        QFile handle(file.first);
        QVERIFY(handle.open(QIODevice::ReadOnly));
        QCOMPARE(handle.readAll(), file.second);
    }
    QCOMPARE(QFileInfo(settingsPath).lastModified(), settingsMtime);
    QCOMPARE(QFileInfo(bookmarksPath).lastModified(), bookmarksMtime);

    // A second launch reuses the same database and identity instead of
    // re-creating or wiping it.
    KnowledgeStore reopened(dbPath);
    QString error;
    QVERIFY2(reopened.open(&error), qPrintable(error));
    QCOMPARE(reopened.userVersion(), 1);
    QCOMPARE(reopened.fileIdForPath(profile + QStringLiteral("/note.md"), &error), fileId);
    QVERIFY2(error.isEmpty(), qPrintable(error));
}

void TestKnowledgeMigration::futureVersionIsRefusedWithoutDataLoss()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dbPath = dir.filePath(QStringLiteral("knowledge.sqlite"));

    QString fileId;
    {
        KnowledgeStore store(dbPath);
        QString error;
        QVERIFY2(store.open(&error), qPrintable(error));
        const QString path = dir.filePath(QStringLiteral("keep-me.md"));
        fileId = store.fileIdForPath(path, &error);
        QVERIFY2(!fileId.isEmpty(), qPrintable(error));
        QVERIFY2(store.setTag(fileId, QStringLiteral("keep"), -1, &error), qPrintable(error));
        QVERIFY2(store.setRating(fileId, 5, &error), qPrintable(error));
    }

    // Pretend a newer build wrote the database: it must be refused, not
    // downgraded, and the rows the old build understands must survive.
    {
        RawConnection raw(dbPath);
        QString error;
        QVERIFY2(raw.open(&error), qPrintable(error));
        QVERIFY2(raw.exec(QStringLiteral("PRAGMA user_version = 99"), {}, &error),
                 qPrintable(error));
    }

    {
        KnowledgeStore store(dbPath);
        QString error;
        QVERIFY(!store.open(&error));
        QVERIFY(!error.isEmpty());
        QVERIFY(error.contains(QStringLiteral("99")) || error.contains(QStringLiteral("newer")));
        QVERIFY(!store.isOpen());
    }

    RawConnection raw(dbPath);
    QString error;
    QVERIFY2(raw.open(&error), qPrintable(error));
    bool ok = false;
    QCOMPARE(raw.scalar(QStringLiteral("PRAGMA user_version"), {}, &ok).toInt(), 99);
    QVERIFY(ok);
    QCOMPARE(raw.scalar(QStringLiteral("SELECT rating FROM files WHERE file_id = ?"),
                        {fileId}, &ok)
                 .toInt(),
             5);
    QVERIFY(ok);
    QCOMPARE(raw.scalar(QStringLiteral("SELECT COUNT(*) FROM file_tags WHERE file_id = ?"),
                        {fileId}, &ok)
                 .toInt(),
             1);
    QVERIFY(ok);
}

QTEST_MAIN(TestKnowledgeMigration)
#include "tst_knowledgemigration.moc"

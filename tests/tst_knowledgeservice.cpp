#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QThread>
#include <atomic>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QUuid>
#include <QtTest>

#include "services/knowledgeservice.h"

class TestKnowledgeService : public QObject
{
    Q_OBJECT

private slots:
    void workerRunsOffGuiThread();
    void requestIdsRouteResults();
    void slowRequestDoesNotConsumeAnotherResult();
    void openFailureIsFailSoft();
    void errorsReturnOnGuiThread();
    void pathMutatorsRejectUrlSchemesWithoutCreatingRows();
    void requestTagsReturnsUsageAndRequestPageRoundTrips();
    void conditionalSavePageReportsConflict();
    void requestPageNeverCreatesFileRows();
    void removeViewUpdatesSavedViews();
    void propertyDefinitionsRemainAvailableAfterRestart();
    void backupDatabaseReportsAPlayableCopy();
    void backupCollisionGetsSuffix();
};

void TestKnowledgeService::workerRunsOffGuiThread()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    KnowledgeService service(dir.filePath("knowledge.sqlite"));
    QSignalSpy started(&service, &KnowledgeService::operationStarted);
    QSignalSpy finished(&service, &KnowledgeService::operationFinished);
    QVERIFY(started.isValid());
    QVERIFY(finished.isValid());
    const int id = service.setRating(dir.filePath("worker.txt"), 4);
    QVERIFY(id > 0);
    QTRY_COMPARE(started.count(), 1);
    QThread *workerThread = started.takeFirst().at(1).value<QThread *>();
    QVERIFY(workerThread);
    QVERIFY(workerThread != service.thread());
    QTRY_COMPARE(finished.count(), 1);
    QCOMPARE(finished.first().at(0).toInt(), id);
    QVERIFY(finished.first().at(1).toBool());
}

void TestKnowledgeService::requestIdsRouteResults()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    KnowledgeService service(dir.filePath("knowledge.sqlite"));
    QSignalSpy finished(&service, &KnowledgeService::operationFinished);
    QSignalSpy batches(&service, &KnowledgeService::knowledgeBatchReady);
    std::atomic<QThread *> batchDeliveryThread{nullptr};
    connect(&service, &KnowledgeService::knowledgeBatchReady, this,
            [&batchDeliveryThread](int, const QVariantList &) {
                batchDeliveryThread.store(QThread::currentThread(), std::memory_order_release);
            }, Qt::DirectConnection);
    QVERIFY(finished.isValid());
    QVERIFY(batches.isValid());

    const int first = service.setRating(dir.filePath("one.txt"), 3);
    const int second = service.setRating(dir.filePath("two.txt"), 5);
    QVERIFY(first > 0);
    QVERIFY(second > first);
    QTRY_COMPARE(finished.count(), 2);
    QCOMPARE(finished.at(0).at(0).toInt(), first);
    QCOMPARE(finished.at(1).at(0).toInt(), second);
    QVERIFY(finished.at(0).at(1).toBool());
    QVERIFY(finished.at(1).at(1).toBool());

    const int batchId = service.requestKnowledge({dir.filePath("one.txt"), dir.filePath("two.txt")});
    QTRY_COMPARE(batches.count(), 1);
    QCOMPARE(batchDeliveryThread.load(std::memory_order_acquire), qApp->thread());
    QCOMPARE(batches.first().at(0).toInt(), batchId);
    const QVariantList rows = batches.first().at(1).toList();
    QCOMPARE(rows.size(), 2);
    QCOMPARE(rows.at(0).toMap().value("rating").toInt(), 3);
    QCOMPARE(rows.at(1).toMap().value("rating").toInt(), 5);
}

void TestKnowledgeService::slowRequestDoesNotConsumeAnotherResult()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dbPath = dir.filePath("knowledge.sqlite");
    KnowledgeService service(dbPath);
    QTRY_VERIFY(service.ready());
    QSignalSpy started(&service, &KnowledgeService::operationStarted);
    QSignalSpy finished(&service, &KnowledgeService::operationFinished);
    QSignalSpy views(&service, &KnowledgeService::savedViewsReady);
    QVERIFY(started.isValid());
    QVERIFY(finished.isValid());
    QVERIFY(views.isValid());

    const QString connection = QStringLiteral("test-lock-%1").arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
    QSqlDatabase locker = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), connection);
    locker.setDatabaseName(dbPath);
    QVERIFY(locker.open());
    {
        QSqlQuery lock(locker);
        QVERIFY(lock.exec(QStringLiteral("BEGIN IMMEDIATE")));
    }

    const int slowId = service.setRating(dir.filePath("locked.txt"), 4);
    const int fastId = service.requestSavedViews();
    QVERIFY(slowId != fastId);
    QTRY_COMPARE(started.count(), 1);
    {
        QSqlQuery unlock(locker);
        QVERIFY(unlock.exec(QStringLiteral("COMMIT")));
    }
    locker.close();
    locker = QSqlDatabase();
    QSqlDatabase::removeDatabase(connection);

    QTRY_COMPARE(finished.count(), 2);
    QTRY_COMPARE(views.count(), 1);
    QCOMPARE(finished.at(0).at(0).toInt(), slowId);
    QCOMPARE(finished.at(1).at(0).toInt(), fastId);
    QCOMPARE(views.first().at(0).toInt(), fastId);
    QVERIFY(finished.at(0).at(1).toBool());
    QVERIFY(finished.at(1).at(1).toBool());
}

void TestKnowledgeService::openFailureIsFailSoft()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString blocker = dir.filePath("not-a-directory");
    QFile file(blocker);
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.close();

    KnowledgeService service(blocker + "/knowledge.sqlite");
    QSignalSpy readySpy(&service, &KnowledgeService::databaseReadyChanged);
    QSignalSpy errorSpy(&service, &KnowledgeService::databaseErrorChanged);
    QSignalSpy finished(&service, &KnowledgeService::operationFinished);
    QVERIFY(readySpy.isValid());
    QVERIFY(errorSpy.isValid());
    QVERIFY(finished.isValid());
    QTRY_VERIFY(!service.error().isEmpty());
    QVERIFY(!service.ready());
    const int id = service.setRating(dir.filePath("ignored.txt"), 2);
    QVERIFY(id > 0);
    QTRY_COMPARE(finished.count(), 1);
    QCOMPARE(finished.first().at(0).toInt(), id);
    QVERIFY(!finished.first().at(1).toBool());
    QVERIFY(!finished.first().at(2).toString().isEmpty());
}

void TestKnowledgeService::errorsReturnOnGuiThread()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    KnowledgeService service(dir.filePath("knowledge.sqlite"));
    QSignalSpy finished(&service, &KnowledgeService::operationFinished);
    std::atomic<QThread *> deliveryThread{nullptr};
    connect(&service, &KnowledgeService::operationFinished, this,
            [&deliveryThread](int, bool, const QString &) {
                deliveryThread.store(QThread::currentThread(), std::memory_order_release);
            }, Qt::DirectConnection);
    QVERIFY(finished.isValid());
    const int id = service.setRating(dir.filePath("bad.txt"), 6);
    QVERIFY(id > 0);
    QTRY_COMPARE(finished.count(), 1);
    QCOMPARE(deliveryThread.load(std::memory_order_acquire), qApp->thread());
    QCOMPARE(finished.first().at(0).toInt(), id);
    QVERIFY(!finished.first().at(1).toBool());
    QVERIFY(finished.first().at(2).toString().contains("rating", Qt::CaseInsensitive));
}

void TestKnowledgeService::pathMutatorsRejectUrlSchemesWithoutCreatingRows()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dbPath = dir.filePath("knowledge.sqlite");
    KnowledgeService service(dbPath);
    QTRY_VERIFY(service.ready());
    QSignalSpy finished(&service, &KnowledgeService::operationFinished);
    QVERIFY(finished.isValid());

    std::atomic<QThread *> deliveryThread{nullptr};
    connect(&service, &KnowledgeService::operationFinished, this,
            [&deliveryThread](int, bool, const QString &) {
                deliveryThread.store(QThread::currentThread(), std::memory_order_release);
            }, Qt::DirectConnection);

    const QString localPath = dir.filePath("local.txt");
    const QStringList invalidPaths{
        QStringLiteral("remote://server/item"),
        QStringLiteral("trash://item"),
        QStringLiteral("sftp://server/item"),
        QStringLiteral("smb://server/share/item"),
        QStringLiteral("mtp://device/item"),
        QStringLiteral("archive://item"),
        QStringLiteral("custom-scheme://item"),
        QStringLiteral("relative/item"),
    };
    QList<int> requestIds;
    for (const QString &path : invalidPaths) {
        requestIds.append(service.setRating(path, 3));
        requestIds.append(service.addTag(path, QStringLiteral("tag")));
        requestIds.append(service.removeTag(path, QStringLiteral("tag")));
        requestIds.append(service.setValue(path, QStringLiteral("key"), QStringLiteral("value")));
        requestIds.append(service.savePage(path, QStringLiteral("page")));
        requestIds.append(service.relinkFile(path, localPath));
        requestIds.append(service.relinkFile(localPath, path));
    }

    QTRY_COMPARE(finished.count(), requestIds.size());
    QCOMPARE(deliveryThread.load(std::memory_order_acquire), qApp->thread());
    for (int i = 0; i < requestIds.size(); ++i) {
        QCOMPARE(finished.at(i).at(0).toInt(), requestIds.at(i));
        QVERIFY(!finished.at(i).at(1).toBool());
        QCOMPARE(finished.at(i).at(2).toString(), QStringLiteral("read-only path"));
    }

    const QString connection = QStringLiteral("path-guard-inspect-%1")
        .arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
    QSqlDatabase inspection = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), connection);
    inspection.setDatabaseName(dbPath);
    QVERIFY(inspection.open());
    QSqlQuery query(inspection);
    QVERIFY(query.exec(QStringLiteral("SELECT COUNT(*) FROM files")));
    QVERIFY(query.next());
    QCOMPARE(query.value(0).toInt(), 0);

    const int localId = service.setRating(localPath, 4);
    requestIds.append(localId);
    QTRY_COMPARE(finished.count(), requestIds.size());
    QCOMPARE(finished.last().at(0).toInt(), localId);
    QVERIFY(finished.last().at(1).toBool());
    QVERIFY(finished.last().at(2).toString().isEmpty());
    QVERIFY(query.exec(QStringLiteral("SELECT COUNT(*) FROM files")));
    QVERIFY(query.next());
    QCOMPARE(query.value(0).toInt(), 1);

    inspection.close();
    inspection = QSqlDatabase();
    QSqlDatabase::removeDatabase(connection);
}

void TestKnowledgeService::requestTagsReturnsUsageAndRequestPageRoundTrips()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    KnowledgeService service(dir.filePath(QStringLiteral("knowledge.sqlite")));
    QTRY_VERIFY(service.ready());
    QSignalSpy finished(&service, &KnowledgeService::operationFinished);
    QSignalSpy tagsReady(&service, &KnowledgeService::tagsReady);
    QSignalSpy pageReady(&service, &KnowledgeService::pageReady);
    QVERIFY(finished.isValid());
    QVERIFY(tagsReady.isValid());
    QVERIFY(pageReady.isValid());

    const QString firstPath = dir.filePath(QStringLiteral("one.txt"));
    const QString secondPath = dir.filePath(QStringLiteral("two.txt"));
    const int firstTag = service.addTag(firstPath, QStringLiteral("Research"));
    const int secondTag = service.addTag(secondPath, QStringLiteral("research"));
    QTRY_COMPARE(finished.count(), 2);
    QCOMPARE(finished.at(0).at(0).toInt(), firstTag);
    QCOMPARE(finished.at(1).at(0).toInt(), secondTag);
    QVERIFY(finished.at(0).at(1).toBool());
    QVERIFY(finished.at(1).at(1).toBool());

    const int tagsId = service.requestTags();
    QTRY_COMPARE(tagsReady.count(), 1);
    QCOMPARE(tagsReady.first().at(0).toInt(), tagsId);
    const QVariantList tags = tagsReady.first().at(1).toList();
    QCOMPARE(tags.size(), 1);
    const QVariantMap tag = tags.first().toMap();
    QVERIFY(!tag.value(QStringLiteral("tag_id")).toString().isEmpty());
    QCOMPARE(tag.value(QStringLiteral("name")).toString(), QStringLiteral("Research"));
    QVERIFY(tag.value(QStringLiteral("color_slot")).toInt() >= 0);
    QVERIFY(tag.value(QStringLiteral("color_slot")).toInt() <= 7);
    QCOMPARE(tag.value(QStringLiteral("usage")).toInt(), 2);
    QTRY_COMPARE(finished.count(), 3);
    QVERIFY(finished.last().at(1).toBool());

    const int removeTag = service.removeTag(secondPath, QStringLiteral("Research"));
    QTRY_COMPARE(finished.count(), 4);
    QCOMPARE(finished.last().at(0).toInt(), removeTag);
    QVERIFY(finished.last().at(1).toBool());
    const int refreshedTagsId = service.requestTags();
    QTRY_COMPARE(tagsReady.count(), 2);
    QCOMPARE(tagsReady.last().at(0).toInt(), refreshedTagsId);
    QCOMPARE(tagsReady.last().at(1).toList().first().toMap()
                 .value(QStringLiteral("usage")).toInt(), 1);
    QTRY_COMPARE(finished.count(), 5);
    QVERIFY(finished.last().at(1).toBool());

    const QString markdown = QStringLiteral("# Page\n\nPersisted note");
    const int savePageId = service.savePage(firstPath, markdown);
    QTRY_COMPARE(finished.count(), 6);
    QCOMPARE(finished.last().at(0).toInt(), savePageId);
    QVERIFY(finished.last().at(1).toBool());
    const int pageId = service.requestPage(firstPath);
    QTRY_COMPARE(pageReady.count(), 1);
    QCOMPARE(pageReady.first().at(0).toInt(), pageId);
    const QVariantMap page = pageReady.first().at(1).toMap();
    QCOMPARE(page.value(QStringLiteral("path")).toString(), firstPath);
    QCOMPARE(page.value(QStringLiteral("markdown")).toString(), markdown);
    QVERIFY(page.value(QStringLiteral("exists")).toBool());
    QVERIFY(page.value(QStringLiteral("updated_ms")).toLongLong() > 0);
    QTRY_COMPARE(finished.count(), 7);
    QVERIFY(finished.last().at(1).toBool());

    const QString emptyPagePath = dir.filePath(QStringLiteral("empty.txt"));
    const int emptyPageId = service.requestPage(emptyPagePath);
    QTRY_COMPARE(pageReady.count(), 2);
    QCOMPARE(pageReady.last().at(0).toInt(), emptyPageId);
    const QVariantMap emptyPage = pageReady.last().at(1).toMap();
    QCOMPARE(emptyPage.value(QStringLiteral("markdown")).toString(), QString());
    QVERIFY(!emptyPage.value(QStringLiteral("exists")).toBool());
    QCOMPARE(emptyPage.value(QStringLiteral("updated_ms")).toLongLong(), 0);
    QTRY_COMPARE(finished.count(), 8);
    QVERIFY(finished.last().at(1).toBool());

}

// R23a: the store checks the version and writes in one transaction; a stale
// expected version comes back as a typed conflict and leaves the page alone.
void TestKnowledgeService::conditionalSavePageReportsConflict()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    KnowledgeService service(dir.filePath("knowledge.sqlite"));
    QTRY_VERIFY(service.ready());
    QSignalSpy saved(&service, &KnowledgeService::pageSaved);
    QSignalSpy finished(&service, &KnowledgeService::operationFinished);
    QSignalSpy pageReady(&service, &KnowledgeService::pageReady);
    const QString path = dir.filePath(QStringLiteral("race.md"));

    // Two writers that both saw "no page yet" (version 0).
    const int first = service.savePage(path, QStringLiteral("first"), 0);
    const int second = service.savePage(path, QStringLiteral("second"), 0);
    QTRY_COMPARE(saved.count(), 2);
    QCOMPARE(saved.at(0).at(0).toInt(), first);
    const QVariantMap a = saved.at(0).at(1).toMap();
    QCOMPARE(a.value("status").toString(), QStringLiteral("saved"));
    const qint64 v1 = a.value("updated_ms").toLongLong();
    QVERIFY(v1 > 0);
    QCOMPARE(saved.at(1).at(0).toInt(), second);
    const QVariantMap b = saved.at(1).at(1).toMap();
    QCOMPARE(b.value("status").toString(), QStringLiteral("conflict"));
    QCOMPARE(b.value("updated_ms").toLongLong(), v1);
    QCOMPARE(b.value("markdown").toString(), QStringLiteral("first"));
    QTRY_COMPARE(finished.count(), 2);
    QVERIFY(finished.at(0).at(1).toBool());
    QVERIFY(!finished.at(1).at(1).toBool());
    QCOMPARE(finished.at(1).at(2).toString(), QStringLiteral("conflict"));

    // The stored page is still the first writer's.
    service.requestPage(path);
    QTRY_COMPARE(pageReady.count(), 1);
    QCOMPARE(pageReady.first().at(1).toMap().value("markdown").toString(), QStringLiteral("first"));

    // Writing against the current version succeeds, and versions strictly increase
    // even within one millisecond.
    service.savePage(path, QStringLiteral("third"), v1);
    QTRY_COMPARE(saved.count(), 3);
    QCOMPARE(saved.at(2).at(1).toMap().value("status").toString(), QStringLiteral("saved"));
    const qint64 v2 = saved.at(2).at(1).toMap().value("updated_ms").toLongLong();
    QVERIFY(v2 > v1);
    service.savePage(path, QStringLiteral("fourth"), v2);
    QTRY_COMPARE(saved.count(), 4);
    QVERIFY(saved.at(3).at(1).toMap().value("updated_ms").toLongLong() > v2);

    // Unconditional (-1) keeps the old behaviour.
    service.savePage(path, QStringLiteral("forced"));
    QTRY_COMPARE(saved.count(), 5);
    QCOMPARE(saved.at(4).at(1).toMap().value("status").toString(), QStringLiteral("saved"));
}

// R23b: reading a page never inserts a files row: not for sftp:// or trash://
// (which normalizePathKey would turn into bogus local keys), not for a local
// file without knowledge either.
void TestKnowledgeService::requestPageNeverCreatesFileRows()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dbPath = dir.filePath("knowledge.sqlite");
    KnowledgeService service(dbPath);
    QTRY_VERIFY(service.ready());
    QSignalSpy pageReady(&service, &KnowledgeService::pageReady);
    const QStringList paths{QStringLiteral("sftp://host/home/me/report.pdf"),
                            QStringLiteral("trash:///report.pdf"),
                            dir.filePath(QStringLiteral("plain.txt"))};
    for (const QString &path : paths)
        service.requestPage(path);
    QTRY_COMPARE(pageReady.count(), paths.size());
    for (int i = 0; i < paths.size(); ++i) {
        const QVariantMap page = pageReady.at(i).at(1).toMap();
        QCOMPARE(page.value("path").toString(), paths.at(i));
        QVERIFY(!page.value("exists").toBool());
        QCOMPARE(page.value("updated_ms").toLongLong(), 0);
    }

    const QString connection = QStringLiteral("page-read-inspect-%1")
        .arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
    {
        QSqlDatabase inspection = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), connection);
        inspection.setDatabaseName(dbPath);
        QVERIFY(inspection.open());
        QSqlQuery query(inspection);
        QVERIFY(query.exec(QStringLiteral("SELECT COUNT(*) FROM files")));
        QVERIFY(query.next());
        QCOMPARE(query.value(0).toInt(), 0);
    }
    QSqlDatabase::removeDatabase(connection);
}

void TestKnowledgeService::removeViewUpdatesSavedViews()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    KnowledgeService service(dir.filePath(QStringLiteral("knowledge.sqlite")));
    QTRY_VERIFY(service.ready());
    QSignalSpy finished(&service, &KnowledgeService::operationFinished);
    QSignalSpy changed(&service, &KnowledgeService::savedViewsChanged);
    QSignalSpy viewsReady(&service, &KnowledgeService::savedViewsReady);
    QVERIFY(finished.isValid());
    QVERIFY(changed.isValid());
    QVERIFY(viewsReady.isValid());

    const int saveId = service.saveView({{QStringLiteral("name"), QStringLiteral("Review")},
                                         {QStringLiteral("view_type"), QStringLiteral("list")}});
    QTRY_COMPARE(finished.count(), 1);
    QCOMPARE(finished.first().at(0).toInt(), saveId);
    QVERIFY(finished.first().at(1).toBool());
    QCOMPARE(changed.count(), 1);

    const int listId = service.requestSavedViews();
    QTRY_COMPARE(viewsReady.count(), 1);
    QCOMPARE(viewsReady.first().at(0).toInt(), listId);
    const QVariantList views = viewsReady.first().at(1).toList();
    QCOMPARE(views.size(), 1);
    const QString viewId = views.first().toMap().value(QStringLiteral("view_id")).toString();
    QVERIFY(!viewId.isEmpty());
    QTRY_COMPARE(finished.count(), 2);
    QVERIFY(finished.last().at(1).toBool());

    const int removeId = service.removeView(viewId);
    QTRY_COMPARE(finished.count(), 3);
    QCOMPARE(finished.last().at(0).toInt(), removeId);
    QVERIFY(finished.last().at(1).toBool());
    QCOMPARE(changed.count(), 2);

    const int emptyListId = service.requestSavedViews();
    QTRY_COMPARE(viewsReady.count(), 2);
    QCOMPARE(viewsReady.last().at(0).toInt(), emptyListId);
    QVERIFY(viewsReady.last().at(1).toList().isEmpty());
    QTRY_COMPARE(finished.count(), 4);
    QVERIFY(finished.last().at(1).toBool());
}

void TestKnowledgeService::propertyDefinitionsRemainAvailableAfterRestart()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dbPath = dir.filePath("knowledge.sqlite");
    {
        KnowledgeService service(dbPath);
        QSignalSpy finished(&service, &KnowledgeService::operationFinished);
        QSignalSpy changed(&service, &KnowledgeService::propertyDefinitionsChanged);
        QTRY_VERIFY(service.ready());
        const int defineId = service.defineProperty("status", "Status", "text");
        QTRY_COMPARE(finished.count(), 1);
        QCOMPARE(changed.count(), 1);
        QCOMPARE(finished.first().at(0).toInt(), defineId);
        QVERIFY(finished.first().at(1).toBool());
    }
    {
        KnowledgeService service(dbPath);
        QSignalSpy definitions(&service, &KnowledgeService::definitionsReady);
        QSignalSpy finished(&service, &KnowledgeService::operationFinished);
        QTRY_VERIFY(service.ready());
        const int requestId = service.requestPropertyDefinitions();
        QTRY_COMPARE(definitions.count(), 1);
        QCOMPARE(definitions.first().at(0).toInt(), requestId);
        const QVariantList rows = definitions.first().at(1).toList();
        QCOMPARE(rows.size(), 1);
        QCOMPARE(rows.first().toMap().value("key").toString(), QStringLiteral("status"));
        QTRY_COMPARE(finished.count(), 1);
        QCOMPARE(finished.first().at(0).toInt(), requestId);
        QVERIFY(finished.first().at(1).toBool());
    }
}

void TestKnowledgeService::backupDatabaseReportsAPlayableCopy()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dbPath = dir.filePath("knowledge.sqlite");
    KnowledgeService service(dbPath);
    QSignalSpy finished(&service, &KnowledgeService::operationFinished);
    QSignalSpy backups(&service, &KnowledgeService::databaseBackupReady);
    QTRY_VERIFY(service.ready());

    const int ratingId = service.setRating(dir.filePath("note.txt"), 4);
    QTRY_COMPARE(finished.count(), 1);
    QVERIFY(finished.first().at(1).toBool());
    Q_UNUSED(ratingId);

    const QVariantMap info = service.databaseInfo();
    QCOMPARE(info.value("path").toString(), dbPath);
    QCOMPARE(info.value("folder").toString(), dir.path());
    qint64 expectedSize = QFileInfo(dbPath).size();
    const QFileInfo wal(dbPath + QStringLiteral("-wal"));
    if (wal.exists())
        expectedSize += wal.size();
    QCOMPARE(info.value("size").toLongLong(), expectedSize);
    QVERIFY(info.value("size").toLongLong() > 0);
    QCOMPARE(service.databaseFolderUrl().toLocalFile(), dir.path());

    const int backupId = service.backupDatabase();
    QTRY_COMPARE(backups.count(), 1);
    QCOMPARE(backups.first().at(0).toInt(), backupId);
    QCOMPARE(backups.first().at(2).toString(), QString());
    const QString backup = backups.first().at(1).toString();
    QVERIFY2(backup.startsWith(dir.path() + "/backups/knowledge-"), qPrintable(backup));
    QVERIFY(backup.endsWith(".sqlite"));
    QVERIFY(QFileInfo::exists(backup));
    QTRY_VERIFY(finished.count() >= 2);
    QCOMPARE(finished.last().at(0).toInt(), backupId);
    QVERIFY(finished.last().at(1).toBool());

    const QString connection = QStringLiteral("backup-check-%1")
        .arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
    {
        QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), connection);
        db.setDatabaseName(backup);
        QVERIFY2(db.open(), qPrintable(db.lastError().text()));
        QSqlQuery query(db);
        QVERIFY(query.exec(QStringLiteral("PRAGMA user_version")));
        QVERIFY(query.next());
        QCOMPARE(query.value(0).toInt(), 1);
        QVERIFY(query.exec(QStringLiteral("SELECT rating FROM files LIMIT 1")));
        QVERIFY(query.next());
        QCOMPARE(query.value(0).toInt(), 4);
    }
    QSqlDatabase::removeDatabase(connection);
}

void TestKnowledgeService::backupCollisionGetsSuffix()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString backupFolder = dir.filePath(QStringLiteral("backups"));
    QVERIFY(QDir().mkpath(backupFolder));

    // Pre-create the exact second-resolution names the worker can choose. The
    // worker must then pick the -N suffix instead of overwriting.
    const QDateTime now = QDateTime::currentDateTime();
    for (int i = 0; i <= 5; ++i) {
        const QString stem = QStringLiteral("knowledge-")
            + now.addSecs(i).toString(QStringLiteral("yyyyMMdd-HHmmss"));
        QFile seed(backupFolder + QLatin1Char('/') + stem + QStringLiteral(".sqlite"));
        QVERIFY(seed.open(QIODevice::WriteOnly));
        seed.write("occupied");
    }

    KnowledgeService service(dir.filePath("knowledge.sqlite"));
    QSignalSpy finished(&service, &KnowledgeService::operationFinished);
    QSignalSpy backups(&service, &KnowledgeService::databaseBackupReady);
    QTRY_VERIFY(service.ready());
    const int id = service.backupDatabase();
    QTRY_COMPARE(backups.count(), 1);
    QCOMPARE(backups.first().at(0).toInt(), id);
    QCOMPARE(backups.first().at(2).toString(), QString());
    const QString path = backups.first().at(1).toString();
    const QRegularExpression suffixed(
        QStringLiteral(R"(knowledge-\d{8}-\d{6}-\d+\.sqlite$)"));
    QVERIFY2(suffixed.match(path).hasMatch(), qPrintable(path));
    QVERIFY(QFileInfo::exists(path));
    QTRY_COMPARE(finished.count(), 1);
    QVERIFY(finished.first().at(1).toBool());
}

QTEST_GUILESS_MAIN(TestKnowledgeService)
#include "tst_knowledgeservice.moc"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QThread>
#include <atomic>
#include <QSqlDatabase>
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
    void propertyDefinitionsRemainAvailableAfterRestart();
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

QTEST_GUILESS_MAIN(TestKnowledgeService)
#include "tst_knowledgeservice.moc"

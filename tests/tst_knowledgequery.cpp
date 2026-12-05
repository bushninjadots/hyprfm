#include <QDate>
#include <QDir>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QThread>
#include <QtTest>
#include <atomic>

#include "services/knowledgeservice.h"
#include "services/knowledgestore.h"

namespace {

QVariantMap clause(const QString &field, const QString &op, const QVariant &value = QVariant())
{
    QVariantMap node = {{QStringLiteral("field"), field}, {QStringLiteral("op"), op}};
    if (value.isValid()) node.insert(QStringLiteral("value"), value);
    return node;
}

QVariantMap propertyClause(const QString &key, const QString &op,
                           const QVariant &value = QVariant())
{
    QVariantMap node = {{QStringLiteral("field"), QStringLiteral("property")},
                        {QStringLiteral("key"), key},
                        {QStringLiteral("op"), op}};
    if (value.isValid()) node.insert(QStringLiteral("value"), value);
    return node;
}

QStringList rowIds(const QVariantMap &result)
{
    QStringList ids;
    for (const QVariant &entry : result.value(QStringLiteral("rows")).toList())
        ids.append(entry.toMap().value(QStringLiteral("file_id")).toString());
    return ids;
}

} // namespace

class TestKnowledgeQuery : public QObject
{
    Q_OBJECT

private slots:
    void queryRoutesResultsOffGuiThread();
    void invalidAstFailsSoftAndKeepsTheDatabaseUsable();
    void injectionStringsStayBoundAsValues();
    void groupingAndStablePagination();
    void remainingOperatorFamilies();
    void equivalentPathsAndDuplicateHashesStayDistinct();
};

void TestKnowledgeQuery::queryRoutesResultsOffGuiThread()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    KnowledgeService service(dir.filePath(QStringLiteral("knowledge.sqlite")));
    QTRY_VERIFY(service.ready());
    QSignalSpy finished(&service, &KnowledgeService::operationFinished);
    QSignalSpy queries(&service, &KnowledgeService::queryReady);
    QVERIFY(finished.isValid());
    QVERIFY(queries.isValid());

    std::atomic<QThread *> deliveryThread{nullptr};
    connect(&service, &KnowledgeService::queryReady, this,
            [&deliveryThread](int, const QVariantMap &) {
                deliveryThread.store(QThread::currentThread(), std::memory_order_release);
            }, Qt::DirectConnection);

    const QString path = dir.filePath(QStringLiteral("report.md"));
    service.setRating(path, 4);
    QTRY_COMPARE(finished.count(), 1);
    QVERIFY(finished.at(0).at(1).toBool());
    service.addTag(path, QStringLiteral("Research"));
    QTRY_COMPARE(finished.count(), 2);
    QVERIFY(finished.at(1).at(1).toBool());
    service.defineProperty(QStringLiteral("status"), QStringLiteral("Status"),
                           QStringLiteral("enum"),
                           {QVariantMap({{QStringLiteral("value"), QStringLiteral("todo")},
                                         {QStringLiteral("label"), QStringLiteral("Todo")}})});
    QTRY_COMPARE(finished.count(), 3);
    QVERIFY(finished.at(2).at(1).toBool());
    service.setValue(path, QStringLiteral("status"), QStringLiteral("todo"));
    QTRY_COMPARE(finished.count(), 4);
    QVERIFY(finished.at(3).at(1).toBool());
    service.savePage(path, QStringLiteral("# Notes"));
    QTRY_COMPARE(finished.count(), 5);
    QVERIFY(finished.at(4).at(1).toBool());

    const QVariantMap ast = {
        {QStringLiteral("version"), 1},
        {QStringLiteral("all"),
         QVariantList({clause(QStringLiteral("rating"), QStringLiteral("gte"), 3),
                       clause(QStringLiteral("tag"), QStringLiteral("has"),
                              QStringLiteral("research"))})},
    };
    const int requestId = service.runQuery(ast, 10, 0);
    QVERIFY(requestId > 0);
    QTRY_COMPARE(queries.count(), 1);
    QCOMPARE(queries.first().at(0).toInt(), requestId);
    QCOMPARE(deliveryThread.load(std::memory_order_acquire), qApp->thread());

    const QVariantMap result = queries.first().at(1).toMap();
    QVERIFY(result.value(QStringLiteral("error")).toString().isEmpty());
    QCOMPARE(result.value(QStringLiteral("total")).toInt(), 1);
    const QVariantList rows = result.value(QStringLiteral("rows")).toList();
    QCOMPARE(rows.size(), 1);
    const QVariantMap row = rows.first().toMap();
    QCOMPARE(row.value(QStringLiteral("path")).toString(), path);
    QCOMPARE(row.value(QStringLiteral("name")).toString(), QStringLiteral("report.md"));
    QCOMPARE(row.value(QStringLiteral("rating")).toInt(), 4);
    QCOMPARE(row.value(QStringLiteral("tag_names")).toStringList(),
             QStringList({QStringLiteral("Research")}));
    QCOMPARE(row.value(QStringLiteral("values")).toMap()
                 .value(QStringLiteral("status")).toString(),
             QStringLiteral("todo"));
    QCOMPARE(row.value(QStringLiteral("page_count")).toInt(), 1);

    QTRY_COMPARE(finished.count(), 6);
    QCOMPARE(finished.last().at(0).toInt(), requestId);
    QVERIFY(finished.last().at(1).toBool());
}

void TestKnowledgeQuery::invalidAstFailsSoftAndKeepsTheDatabaseUsable()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    KnowledgeService service(dir.filePath(QStringLiteral("knowledge.sqlite")));
    QTRY_VERIFY(service.ready());
    QSignalSpy finished(&service, &KnowledgeService::operationFinished);
    QSignalSpy queries(&service, &KnowledgeService::queryReady);

    const QString path = dir.filePath(QStringLiteral("valid.txt"));
    service.setRating(path, 2);
    QTRY_COMPARE(finished.count(), 1);
    QVERIFY(finished.first().at(1).toBool());

    const QList<QVariantMap> invalid = {
        clause(QStringLiteral("not_a_field"), QStringLiteral("eq"), 1),
        clause(QStringLiteral("rating"), QStringLiteral("between"), 1),
        clause(QStringLiteral("tag"), QStringLiteral("equals"), QStringLiteral("alpha")),
        clause(QStringLiteral("missing"), QStringLiteral("ne"), true),
        QVariantMap({{QStringLiteral("version"), 2},
                     {QStringLiteral("all"),
                      QVariantList({clause(QStringLiteral("rating"), QStringLiteral("gte"), 0)})}}),
    };
    int expectedFinished = 1;
    for (const QVariantMap &ast : invalid) {
        const int requestId = service.runQuery(ast, 10, 0);
        QVERIFY(requestId > 0);
        ++expectedFinished;
        QTRY_COMPARE(queries.count(), expectedFinished - 1);
        const QVariantMap result = queries.last().at(1).toMap();
        QVERIFY(!result.value(QStringLiteral("error")).toString().isEmpty());
        QVERIFY(result.value(QStringLiteral("rows")).toList().isEmpty());
        QCOMPARE(result.value(QStringLiteral("total")).toInt(), 0);
        QTRY_COMPARE(finished.count(), expectedFinished);
        QCOMPARE(finished.last().at(0).toInt(), requestId);
        QVERIFY(!finished.last().at(1).toBool());
    }

    const int negativeLimit = service.runQuery(QVariantMap(), -1, 0);
    QVERIFY(negativeLimit > 0);
    QTRY_COMPARE(queries.count(), invalid.size() + 1);
    QVERIFY(!queries.last().at(1).toMap().value(QStringLiteral("error")).toString().isEmpty());
    ++expectedFinished;
    QTRY_COMPARE(finished.count(), expectedFinished);
    QVERIFY(!finished.last().at(1).toBool());

    // The failed validations did not widen, corrupt or lock the database.
    const int validId = service.runQuery(QVariantMap(), 10, 0);
    QVERIFY(validId > 0);
    QTRY_COMPARE(queries.count(), invalid.size() + 2);
    const QVariantMap valid = queries.last().at(1).toMap();
    QVERIFY(valid.value(QStringLiteral("error")).toString().isEmpty());
    QCOMPARE(valid.value(QStringLiteral("total")).toInt(), 1);
    QCOMPARE(valid.value(QStringLiteral("rows")).toList().size(), 1);
    ++expectedFinished;
    QTRY_COMPARE(finished.count(), expectedFinished);
    QVERIFY(finished.last().at(1).toBool());
}

void TestKnowledgeQuery::injectionStringsStayBoundAsValues()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    KnowledgeService service(dir.filePath(QStringLiteral("knowledge.sqlite")));
    QTRY_VERIFY(service.ready());
    QSignalSpy finished(&service, &KnowledgeService::operationFinished);
    QSignalSpy queries(&service, &KnowledgeService::queryReady);

    const QString path = dir.filePath(QStringLiteral("safe.txt"));
    const QString injection = QStringLiteral("x' OR 1=1 --");
    service.addTag(path, QStringLiteral("ordinary"));
    QTRY_COMPARE(finished.count(), 1);
    service.defineProperty(QStringLiteral("note"), QStringLiteral("Note"),
                           QStringLiteral("text"));
    QTRY_COMPARE(finished.count(), 2);
    service.setValue(path, QStringLiteral("note"), injection);
    QTRY_COMPARE(finished.count(), 3);
    QVERIFY(finished.last().at(1).toBool());

    const int tagId = service.runQuery(
        clause(QStringLiteral("tag"), QStringLiteral("has_any"), injection), 10, 0);
    QTRY_COMPARE(queries.count(), 1);
    QCOMPARE(queries.last().at(0).toInt(), tagId);
    QVERIFY(queries.last().at(1).toMap().value(QStringLiteral("error")).toString().isEmpty());
    QCOMPARE(queries.last().at(1).toMap().value(QStringLiteral("total")).toInt(), 0);

    const int valueId = service.runQuery(
        propertyClause(QStringLiteral("note"), QStringLiteral("eq"), injection), 10, 0);
    QTRY_COMPARE(queries.count(), 2);
    QCOMPARE(queries.last().at(0).toInt(), valueId);
    QCOMPARE(queries.last().at(1).toMap().value(QStringLiteral("total")).toInt(), 1);

    const int dropId = service.runQuery(
        clause(QStringLiteral("files; DROP TABLE files"), QStringLiteral("eq"), 1), 10, 0);
    QTRY_COMPARE(queries.count(), 3);
    QCOMPARE(queries.last().at(0).toInt(), dropId);
    QVERIFY(!queries.last().at(1).toMap().value(QStringLiteral("error")).toString().isEmpty());

    // Existing rows still answer, so no table was dropped or widened.
    const int afterId = service.runQuery(QVariantMap(), 10, 0);
    QTRY_COMPARE(queries.count(), 4);
    QCOMPARE(queries.last().at(0).toInt(), afterId);
    QCOMPARE(queries.last().at(1).toMap().value(QStringLiteral("total")).toInt(), 1);
    QTRY_COMPARE(finished.count(), 7);
    for (int i = 3; i < finished.count(); ++i) {
        const bool ok = finished.at(i).at(1).toBool();
        const int id = finished.at(i).at(0).toInt();
        if (id == dropId) QVERIFY(!ok);
        else QVERIFY(ok);
    }
}

void TestKnowledgeQuery::groupingAndStablePagination()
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
    QVERIFY2(store.defineProperty(QStringLiteral("due"), QStringLiteral("Due"),
                                  QStringLiteral("date"), {}, &error),
             qPrintable(error));

    const QDate today = QDate::currentDate();
    QStringList ids;
    for (int i = 1; i <= 5; ++i) {
        const QString id = store.fileIdForPath(
            dir.filePath(QStringLiteral("f%1.txt").arg(i)), &error);
        QVERIFY(!id.isEmpty());
        ids.append(id);
        QVERIFY2(store.setRating(id, i, &error), qPrintable(error));
        QVERIFY2(store.setValue(id, QStringLiteral("due"),
                                today.addDays(-i * 5), &error),
                 qPrintable(error));
    }
    QVERIFY2(store.setTag(ids[0], QStringLiteral("alpha"), -1, &error), qPrintable(error));
    QVERIFY2(store.setTag(ids[0], QStringLiteral("beta"), -1, &error), qPrintable(error));
    QVERIFY2(store.setTag(ids[1], QStringLiteral("alpha"), -1, &error), qPrintable(error));
    QVERIFY2(store.setTag(ids[2], QStringLiteral("beta"), -1, &error), qPrintable(error));
    QVERIFY2(store.setTag(ids[4], QStringLiteral("Gamma"), -1, &error), qPrintable(error));
    QVERIFY2(store.setValue(ids[0], QStringLiteral("status"), QStringLiteral("todo"), &error),
             qPrintable(error));
    QVERIFY2(store.setValue(ids[2], QStringLiteral("status"), QStringLiteral("todo"), &error),
             qPrintable(error));

    QString lastQueryError;
    const auto run = [&](const QVariantMap &ast, int limit, int offset) {
        QString queryError;
        const QVariantMap result = store.query(ast, limit, offset, &queryError);
        lastQueryError = queryError.isEmpty()
            ? result.value(QStringLiteral("error")).toString() : queryError;
        return result;
    };

    const QVariantMap gammaOrTodo = {
        {QStringLiteral("any"),
         QVariantList({clause(QStringLiteral("tag"), QStringLiteral("has_any"),
                              QStringLiteral("gamma")),
                       propertyClause(QStringLiteral("status"), QStringLiteral("eq"),
                                      QStringLiteral("todo"))})},
    };
    const QVariantMap group = {
        {QStringLiteral("version"), 1},
        {QStringLiteral("all"),
         QVariantList({clause(QStringLiteral("rating"), QStringLiteral("gte"), 2),
                       gammaOrTodo})},
    };
    QVariantMap result = run(group, 10, 0);
    QCOMPARE(result.value(QStringLiteral("total")).toInt(), 2);
    // f2 has rating 2 and neither gamma nor todo; f3/f5 match through the group.
    QCOMPARE(rowIds(result), QStringList({ids[2], ids[4]}));

    result = run(QVariantMap({{QStringLiteral("none"),
                               QVariantList({clause(QStringLiteral("tag"),
                                                    QStringLiteral("has_any"),
                                                    QStringLiteral("alpha"))})}}),
                 10, 0);
    QCOMPARE(result.value(QStringLiteral("total")).toInt(), 3);
    QCOMPARE(rowIds(result), QStringList({ids[2], ids[3], ids[4]}));

    result = run(QVariantMap({{QStringLiteral("not"),
                               clause(QStringLiteral("tag"), QStringLiteral("has_any"),
                                      QStringLiteral("alpha"))}}),
                 10, 0);
    QCOMPARE(result.value(QStringLiteral("total")).toInt(), 3);

    // Date grouping stays inside the fixed AST, never SQL text.
    result = run(QVariantMap({{QStringLiteral("all"),
                               QVariantList({propertyClause(QStringLiteral("due"),
                                                            QStringLiteral("before"),
                                                            today.addDays(-12)),
                                             clause(QStringLiteral("rating"),
                                                    QStringLiteral("gt"), 2)})}}),
                 10, 0);
    QCOMPARE(rowIds(result), QStringList({ids[2], ids[3], ids[4]}));
    QVERIFY2(lastQueryError.isEmpty(), qPrintable(lastQueryError));

    // Paging is stable on path_key and totals stay global.
    QString pagedError;
    QStringList pagedIds;
    for (int offset = 0; offset < 5; offset += 2) {
        result = run(QVariantMap(), 2, offset);
        pagedError = lastQueryError;
        QCOMPARE(result.value(QStringLiteral("total")).toInt(), 5);
        for (const QVariant &row : result.value(QStringLiteral("rows")).toList())
            pagedIds.append(row.toMap().value(QStringLiteral("file_id")).toString());
    }
    QVERIFY2(pagedError.isEmpty(), qPrintable(pagedError));
    QCOMPARE(pagedIds, ids);
}

void TestKnowledgeQuery::remainingOperatorFamilies()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    KnowledgeStore store(dir.filePath(QStringLiteral("knowledge.sqlite")));
    QString error;
    QVERIFY2(store.open(&error), qPrintable(error));

    const QStringList paths = {dir.filePath(QStringLiteral("a.txt")),
                               dir.filePath(QStringLiteral("b.txt")),
                               dir.filePath(QStringLiteral("c.png"))};
    QStringList ids;
    for (int i = 0; i < paths.size(); ++i) {
        QVERIFY2(store.upsertFile(paths[i], 10 + i, 1000 + i,
                                  i == 2 ? QStringLiteral("image/png")
                                         : QStringLiteral("text/plain"),
                                  &error),
                 qPrintable(error));
        const QString id = store.fileIdForPath(paths[i], &error);
        QVERIFY(!id.isEmpty());
        ids.append(id);
        QVERIFY2(store.setRating(id, i + 1, &error), qPrintable(error));
    }
    QVERIFY2(store.setTag(ids[0], QStringLiteral("alpha"), -1, &error), qPrintable(error));
    QVERIFY2(store.setTag(ids[0], QStringLiteral("beta"), -1, &error), qPrintable(error));
    QVERIFY2(store.setTag(ids[1], QStringLiteral("alpha"), -1, &error), qPrintable(error));
    QVERIFY2(store.savePage(ids[0], QStringLiteral("# page"), &error), qPrintable(error));
    QVERIFY2(store.markMissing(ids[2], true, &error), qPrintable(error));

    QString lastQueryError;
    const auto total = [&](const QVariantMap &ast) {
        QString queryError;
        const QVariantMap result = store.query(ast, 10, 0, &queryError);
        lastQueryError = queryError.isEmpty()
            ? result.value(QStringLiteral("error")).toString() : queryError;
        return result.value(QStringLiteral("total")).toInt();
    };

    // Tag aliases and set operators.
    QCOMPARE(total(clause(QStringLiteral("tag"), QStringLiteral("has"),
                          QStringLiteral("alpha"))), 2);
    QCOMPARE(total(clause(QStringLiteral("tag"), QStringLiteral("has_any"),
                          QStringList({QStringLiteral("alpha"), QStringLiteral("beta")}))), 2);
    QCOMPARE(total(clause(QStringLiteral("tag"), QStringLiteral("has_all"),
                          QStringList({QStringLiteral("alpha"), QStringLiteral("beta")}))), 1);
    QCOMPARE(total(clause(QStringLiteral("tag"), QStringLiteral("has_none"),
                          QStringLiteral("alpha"))), 1);

    // Pages.
    QCOMPARE(total(clause(QStringLiteral("page"), QStringLiteral("has"))), 1);
    QCOMPARE(total(clause(QStringLiteral("page"), QStringLiteral("is_empty"))), 2);

    // MIME and path text operators.
    QCOMPARE(total(clause(QStringLiteral("mime"), QStringLiteral("eq"),
                          QStringLiteral("image/png"))), 1);
    QCOMPARE(total(clause(QStringLiteral("mime"), QStringLiteral("contains"),
                          QStringLiteral("text/"))), 2);
    QCOMPARE(total(clause(QStringLiteral("mime"), QStringLiteral("prefix"),
                          QStringLiteral("image/"))), 1);
    QCOMPARE(total(clause(QStringLiteral("path"), QStringLiteral("prefix"),
                          dir.path())), 3);
    QCOMPARE(total(clause(QStringLiteral("path"), QStringLiteral("contains"),
                          QStringLiteral("b.txt"))), 1);

    // Missing and the whole rating operator set.
    QCOMPARE(total(clause(QStringLiteral("missing"), QStringLiteral("eq"), true)), 1);
    QCOMPARE(total(clause(QStringLiteral("missing"), QStringLiteral("eq"), false)), 2);
    QCOMPARE(total(clause(QStringLiteral("rating"), QStringLiteral("eq"), 2)), 1);
    QCOMPARE(total(clause(QStringLiteral("rating"), QStringLiteral("ne"), 2)), 2);
    QCOMPARE(total(clause(QStringLiteral("rating"), QStringLiteral("gt"), 2)), 1);
    QCOMPARE(total(clause(QStringLiteral("rating"), QStringLiteral("lt"), 2)), 1);
    QCOMPARE(total(clause(QStringLiteral("rating"), QStringLiteral("gte"), 2)), 2);
    QCOMPARE(total(clause(QStringLiteral("rating"), QStringLiteral("lte"), 2)), 2);

    // Invalid operator/type combinations are rejected, not reinterpreted.
    for (const QVariantMap &ast : {clause(QStringLiteral("mime"), QStringLiteral("gt"),
                                          QStringLiteral("image/png")),
                                   clause(QStringLiteral("page"), QStringLiteral("eq"), 1),
                                   clause(QStringLiteral("missing"), QStringLiteral("eq"),
                                          QStringLiteral("yes"))}) {
        QString queryError;
        const QVariantMap result = store.query(ast, 10, 0, &queryError);
        QVERIFY(!queryError.isEmpty());
        QVERIFY(!result.value(QStringLiteral("error")).toString().isEmpty());
    }
}

void TestKnowledgeQuery::equivalentPathsAndDuplicateHashesStayDistinct()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    KnowledgeStore store(dir.filePath(QStringLiteral("knowledge.sqlite")));
    QString error;
    QVERIFY2(store.open(&error), qPrintable(error));

    const QString path = dir.filePath(QStringLiteral("same.txt"));
    const QString equivalent = dir.filePath(QStringLiteral("./same.txt"));
    const QString firstId = store.fileIdForPath(path, &error);
    const QString secondId = store.fileIdForPath(equivalent, &error);
    QVERIFY(!firstId.isEmpty());
    QCOMPARE(secondId, firstId);

    QVariantMap result = store.query(QVariantMap(), 10, 0, &error);
    QVERIFY2(error.isEmpty(), qPrintable(error));
    QCOMPARE(result.value(QStringLiteral("total")).toInt(), 1);

    // A content hash is a relink hint only: two paths keep two identities.
    const QString other = dir.filePath(QStringLiteral("copy.txt"));
    const QString otherId = store.fileIdForPath(other, &error);
    QVERIFY(!otherId.isEmpty());
    QVERIFY(otherId != firstId);
    const QString hash = QStringLiteral("9f86d081884c7d659a2feaa0c55ad015"
                                        "a3bf4f1b2b0b822cd15d6c15b0f00a08");
    QVERIFY2(store.setContentHash(firstId, hash, &error), qPrintable(error));
    QVERIFY2(store.setContentHash(otherId, hash, &error), qPrintable(error));
    result = store.query(QVariantMap(), 10, 0, &error);
    QCOMPARE(result.value(QStringLiteral("total")).toInt(), 2);
    QCOMPARE(rowIds(result), QStringList({otherId, firstId}));
}

QTEST_GUILESS_MAIN(TestKnowledgeQuery)
#include "tst_knowledgequery.moc"

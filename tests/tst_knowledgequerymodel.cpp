#include <QElapsedTimer>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest>

#include "models/knowledgequerymodel.h"
#include "models/savedviewsmodel.h"
#include "services/knowledgeservice.h"

namespace {

bool waitForCount(QSignalSpy &spy, int count, int timeoutMs = 5000)
{
    QElapsedTimer timer;
    timer.start();
    while (spy.count() < count) {
        const int remaining = timeoutMs - int(timer.elapsed());
        if (remaining <= 0) break;
        if (!spy.wait(remaining)) break;
    }
    return spy.count() >= count;
}

bool waitForOperation(QSignalSpy &finished, int count)
{
    return waitForCount(finished, count) && finished.at(count - 1).at(1).toBool();
}

QVariantMap ratingClause(const QString &op, int rating)
{
    return {{QStringLiteral("field"), QStringLiteral("rating")},
            {QStringLiteral("op"), op},
            {QStringLiteral("value"), rating}};
}

void seedFile(KnowledgeService &service, QSignalSpy &finished, int *operations,
              const QString &path, int rating)
{
    service.setRating(path, rating);
    ++*operations;
    QVERIFY(waitForOperation(finished, *operations));
}

} // namespace

class TestKnowledgeQueryModel : public QObject
{
    Q_OBJECT

private slots:
    void rolesAndCount();
    void resetOnQueryChange();
    void staleResultIsDiscarded();
    void paginationAndFetchMore();
    void rowInvalidationUpdatesInPlace();
    void invalidAstSurfacesError();
    void savedViewsLoadInOrder();
    void savedViewsCrudAndScope();
    void savedViewsFailureSurfacesError();
    void savedViewsSignalPropagationAndActiveState();
};

void TestKnowledgeQueryModel::rolesAndCount()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    KnowledgeService service(dir.filePath(QStringLiteral("knowledge.sqlite")));
    QTRY_VERIFY(service.ready());
    QSignalSpy finished(&service, &KnowledgeService::operationFinished);
    int operations = 0;

    const QString path = dir.filePath(QStringLiteral("one.md"));
    seedFile(service, finished, &operations, path, 4);
    service.addTag(path, QStringLiteral("Research"));
    QVERIFY(waitForOperation(finished, ++operations));
    service.defineProperty(QStringLiteral("status"), QStringLiteral("Status"),
                           QStringLiteral("text"));
    QVERIFY(waitForOperation(finished, ++operations));
    service.setValue(path, QStringLiteral("status"), QStringLiteral("open"));
    QVERIFY(waitForOperation(finished, ++operations));
    service.savePage(path, QStringLiteral("# page"));
    QVERIFY(waitForOperation(finished, ++operations));

    KnowledgeQueryModel model(&service);
    QSignalSpy countChanged(&model, &KnowledgeQueryModel::countChanged);
    QSignalSpy aboutInserted(&model, &QAbstractItemModel::rowsAboutToBeInserted);
    QSignalSpy inserted(&model, &QAbstractItemModel::rowsInserted);
    QSignalSpy reset(&model, &QAbstractItemModel::modelReset);
    model.setQuery(QVariantMap());
    model.refresh();
    QTRY_COMPARE(model.count(), 1);
    QCOMPARE(model.rowCount(), 1);
    QVERIFY(!model.loading());
    QVERIFY(model.error().isEmpty());
    QVERIFY(countChanged.count() >= 1);
    QCOMPARE(reset.count(), 1);
    QCOMPARE(inserted.count(), 0);
    QCOMPARE(aboutInserted.count(), 0);

    const QHash<int, QByteArray> roles = model.roleNames();
    for (const QByteArray &role : {QByteArray("path"), QByteArray("name"),
                                   QByteArray("rating"), QByteArray("tags"),
                                   QByteArray("values"), QByteArray("pageCount"),
                                   QByteArray("missing")}) {
        QVERIFY(roles.values().contains(role));
    }

    const QModelIndex index = model.index(0, 0);
    QCOMPARE(model.data(index, KnowledgeQueryModel::PathRole).toString(), path);
    QCOMPARE(model.data(index, KnowledgeQueryModel::NameRole).toString(),
             QStringLiteral("one.md"));
    QCOMPARE(model.data(index, KnowledgeQueryModel::RatingRole).toInt(), 4);
    const QVariantList tags = model.data(index, KnowledgeQueryModel::TagsRole).toList();
    QCOMPARE(tags.size(), 1);
    QCOMPARE(tags.first().toMap().value(QStringLiteral("name")).toString(),
             QStringLiteral("Research"));
    QCOMPARE(model.data(index, KnowledgeQueryModel::TagNamesRole).toStringList(),
             QStringList({QStringLiteral("Research")}));
    QCOMPARE(model.data(index, KnowledgeQueryModel::ValuesRole).toMap()
                 .value(QStringLiteral("status")).toString(),
             QStringLiteral("open"));
    QCOMPARE(model.data(index, KnowledgeQueryModel::PageCountRole).toInt(), 1);
    QCOMPARE(model.data(index, KnowledgeQueryModel::MissingRole).toBool(), false);

    model.setViewType(QStringLiteral("board"));
    QCOMPARE(model.viewType(), QStringLiteral("board"));
    model.setViewType(QStringLiteral("nonsense"));
    QCOMPARE(model.viewType(), QStringLiteral("board"));
}

void TestKnowledgeQueryModel::resetOnQueryChange()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    KnowledgeService service(dir.filePath(QStringLiteral("knowledge.sqlite")));
    QTRY_VERIFY(service.ready());
    QSignalSpy finished(&service, &KnowledgeService::operationFinished);
    int operations = 0;
    const QString first = dir.filePath(QStringLiteral("one.txt"));
    const QString second = dir.filePath(QStringLiteral("two.txt"));
    seedFile(service, finished, &operations, first, 1);
    seedFile(service, finished, &operations, second, 5);

    KnowledgeQueryModel model(&service);
    QSignalSpy aboutInserted(&model, &QAbstractItemModel::rowsAboutToBeInserted);
    QSignalSpy inserted(&model, &QAbstractItemModel::rowsInserted);
    QSignalSpy reset(&model, &QAbstractItemModel::modelReset);
    model.setQuery(QVariantMap());
    model.refresh();
    QTRY_COMPARE(model.count(), 2);
    QCOMPARE(model.rowCount(), 2);
    QCOMPARE(reset.count(), 1);
    QCOMPARE(inserted.count(), 0);
    QCOMPARE(aboutInserted.count(), 0);

    model.setQuery(ratingClause(QStringLiteral("eq"), 5));
    QCOMPARE(model.rowCount(), 0);
    QCOMPARE(model.count(), 0);
    QVERIFY(model.error().isEmpty());
    QVERIFY(!model.loading());
    QCOMPARE(reset.count(), 2);
    QCOMPARE(inserted.count(), 0);
    QCOMPARE(aboutInserted.count(), 0);

    model.refresh();
    QTRY_COMPARE(model.count(), 1);
    QCOMPARE(model.rowCount(), 1);
    QCOMPARE(model.data(model.index(0, 0), KnowledgeQueryModel::RatingRole).toInt(), 5);
    QCOMPARE(reset.count(), 3);
    QCOMPARE(inserted.count(), 0);
    QCOMPARE(aboutInserted.count(), 0);
}

void TestKnowledgeQueryModel::staleResultIsDiscarded()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    KnowledgeService service(dir.filePath(QStringLiteral("knowledge.sqlite")));
    QTRY_VERIFY(service.ready());
    QSignalSpy finished(&service, &KnowledgeService::operationFinished);
    int operations = 0;
    seedFile(service, finished, &operations, dir.filePath(QStringLiteral("one.txt")), 1);
    seedFile(service, finished, &operations, dir.filePath(QStringLiteral("five.txt")), 5);

    KnowledgeQueryModel model(&service);
    QSignalSpy aboutInserted(&model, &QAbstractItemModel::rowsAboutToBeInserted);
    QSignalSpy inserted(&model, &QAbstractItemModel::rowsInserted);
    QSignalSpy reset(&model, &QAbstractItemModel::modelReset);
    model.setQuery(QVariantMap());
    model.refresh();
    // Change the query and queue a second refresh before the event loop has
    // delivered the first result; the first generation must be discarded.
    model.setQuery(ratingClause(QStringLiteral("eq"), 5));
    model.refresh();

    QTRY_COMPARE(model.count(), 1);
    QCOMPARE(model.rowCount(), 1);
    QCOMPARE(model.data(model.index(0, 0), KnowledgeQueryModel::NameRole).toString(),
             QStringLiteral("five.txt"));
    // Only the current generation resets the model; the stale one does neither.
    QCOMPARE(reset.count(), 1);
    QCOMPARE(inserted.count(), 0);
    QCOMPARE(aboutInserted.count(), 0);
}

void TestKnowledgeQueryModel::paginationAndFetchMore()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    KnowledgeService service(dir.filePath(QStringLiteral("knowledge.sqlite")));
    QTRY_VERIFY(service.ready());
    QSignalSpy finished(&service, &KnowledgeService::operationFinished);
    int operations = 0;
    QStringList paths;
    for (int i = 1; i <= 5; ++i) {
        paths.append(dir.filePath(QStringLiteral("f%1.txt").arg(i)));
        seedFile(service, finished, &operations, paths.last(), i);
    }

    KnowledgeQueryModel model(&service);
    QSignalSpy aboutInserted(&model, &QAbstractItemModel::rowsAboutToBeInserted);
    QSignalSpy inserted(&model, &QAbstractItemModel::rowsInserted);
    QSignalSpy reset(&model, &QAbstractItemModel::modelReset);
    model.setPageSize(2);
    QCOMPARE(model.pageSize(), 2);
    model.setQuery(QVariantMap());
    model.refresh();
    QTRY_COMPARE(model.count(), 5);
    QCOMPARE(model.rowCount(), 2);
    QVERIFY(model.canFetchMore(QModelIndex()));
    QCOMPARE(reset.count(), 1);
    QCOMPARE(inserted.count(), 0);
    QCOMPARE(aboutInserted.count(), 0);

    model.loadMore();
    QTRY_COMPARE(model.rowCount(), 4);
    QVERIFY(model.canFetchMore(QModelIndex()));
    QCOMPARE(model.count(), 5);
    QCOMPARE(reset.count(), 1);
    QCOMPARE(inserted.count(), 1);
    QCOMPARE(aboutInserted.count(), 1);
    QCOMPARE(inserted.first().at(1).toInt(), 2);
    QCOMPARE(inserted.first().at(2).toInt(), 3);

    model.fetchMore(QModelIndex());
    QTRY_COMPARE(model.rowCount(), 5);
    QVERIFY(!model.canFetchMore(QModelIndex()));
    QCOMPARE(reset.count(), 1);
    QCOMPARE(inserted.count(), 2);
    QCOMPARE(aboutInserted.count(), 2);
    QCOMPARE(inserted.last().at(1).toInt(), 4);
    QCOMPARE(inserted.last().at(2).toInt(), 4);

    for (int row = 0; row < 5; ++row) {
        QCOMPARE(model.data(model.index(row, 0), KnowledgeQueryModel::PathRole).toString(),
                 paths.at(row));
    }
    QCOMPARE(model.pageSize(), 2);
}

void TestKnowledgeQueryModel::rowInvalidationUpdatesInPlace()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    KnowledgeService service(dir.filePath(QStringLiteral("knowledge.sqlite")));
    QTRY_VERIFY(service.ready());
    QSignalSpy finished(&service, &KnowledgeService::operationFinished);
    int operations = 0;
    const QString path = dir.filePath(QStringLiteral("row.txt"));
    seedFile(service, finished, &operations, path, 1);

    KnowledgeQueryModel model(&service);
    model.setQuery(QVariantMap());
    model.refresh();
    QTRY_COMPARE(model.count(), 1);
    QSignalSpy invalidated(&model, &KnowledgeQueryModel::rowInvalidated);
    QSignalSpy changed(&model, &KnowledgeQueryModel::dataChanged);

    service.setRating(path, 5);
    QVERIFY(waitForOperation(finished, ++operations));
    QTRY_COMPARE(invalidated.count(), 1);
    QCOMPARE(invalidated.first().at(0).toInt(), 0);
    QTRY_VERIFY(changed.count() >= 1);
    QCOMPARE(model.data(model.index(0, 0), KnowledgeQueryModel::RatingRole).toInt(), 5);
    QCOMPARE(model.rowCount(), 1);
    QCOMPARE(model.count(), 1);

    const int beforeTag = changed.count();
    service.addTag(path, QStringLiteral("fresh"));
    QVERIFY(waitForOperation(finished, ++operations));
    QTRY_VERIFY(changed.count() > beforeTag);
    QCOMPARE(model.data(model.index(0, 0), KnowledgeQueryModel::TagNamesRole)
                 .toStringList(),
             QStringList({QStringLiteral("fresh")}));
}

void TestKnowledgeQueryModel::invalidAstSurfacesError()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    KnowledgeService service(dir.filePath(QStringLiteral("knowledge.sqlite")));
    QTRY_VERIFY(service.ready());
    QSignalSpy finished(&service, &KnowledgeService::operationFinished);
    int operations = 0;
    seedFile(service, finished, &operations, dir.filePath(QStringLiteral("ok.txt")), 2);

    KnowledgeQueryModel model(&service);
    model.setQuery({{QStringLiteral("field"), QStringLiteral("no_such_field")},
                    {QStringLiteral("op"), QStringLiteral("eq")},
                    {QStringLiteral("value"), 1}});
    model.refresh();
    QTRY_VERIFY(!model.error().isEmpty());
    QTRY_VERIFY(!model.loading());
    QCOMPARE(model.rowCount(), 0);
    QCOMPARE(model.count(), 0);

    model.setQuery(QVariantMap());
    QVERIFY(model.error().isEmpty());
    model.refresh();
    QTRY_COMPARE(model.count(), 1);
}

void TestKnowledgeQueryModel::savedViewsLoadInOrder()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    KnowledgeService service(dir.filePath(QStringLiteral("knowledge.sqlite")));
    QTRY_VERIFY(service.ready());
    QSignalSpy finished(&service, &KnowledgeService::operationFinished);
    int operations = 0;

    service.saveView({{QStringLiteral("name"), QStringLiteral("Zeta")},
                      {QStringLiteral("view_type"), QStringLiteral("list")},
                      {QStringLiteral("sort_order"), 2}});
    QVERIFY(waitForOperation(finished, ++operations));
    service.saveView({{QStringLiteral("name"), QStringLiteral("Alpha")},
                      {QStringLiteral("view_type"), QStringLiteral("board")},
                      {QStringLiteral("sort_order"), 1},
                      {QStringLiteral("query"), ratingClause(QStringLiteral("gte"), 3)},
                      {QStringLiteral("presentation"),
                       QVariantMap({{QStringLiteral("scope"), QStringLiteral("folder")},
                                    {QStringLiteral("group"), QStringLiteral("status")}})}});
    QVERIFY(waitForOperation(finished, ++operations));

    SavedViewsModel model(&service);
    QTRY_COMPARE(model.count(), 2);
    QCOMPARE(model.data(model.index(0, 0), SavedViewsModel::NameRole).toString(),
             QStringLiteral("Alpha"));
    QCOMPARE(model.data(model.index(1, 0), SavedViewsModel::NameRole).toString(),
             QStringLiteral("Zeta"));
    QCOMPARE(model.data(model.index(0, 0), SavedViewsModel::ViewTypeRole).toString(),
             QStringLiteral("board"));
    QCOMPARE(model.data(model.index(0, 0), SavedViewsModel::ScopeRole).toString(),
             QStringLiteral("folder"));
    QCOMPARE(model.data(model.index(0, 0), SavedViewsModel::QueryRole).toMap()
                 .value(QStringLiteral("field")).toString(),
             QStringLiteral("rating"));
    QCOMPARE(model.data(model.index(0, 0), SavedViewsModel::PresentationRole).toMap()
                 .value(QStringLiteral("group")).toString(),
             QStringLiteral("status"));
    QCOMPARE(model.data(model.index(0, 0), SavedViewsModel::SortOrderRole).toInt(), 1);

    const QString id = model.data(model.index(0, 0), SavedViewsModel::ViewIdRole).toString();
    QVERIFY(!id.isEmpty());
    QCOMPARE(model.rowForId(id), 0);
    QCOMPARE(model.view(0).value(QStringLiteral("view_id")).toString(), id);
    QVERIFY(model.view(99).isEmpty());
    QVERIFY(model.roleNames().values().contains(QByteArray("scope")));
    QVERIFY(model.roleNames().values().contains(QByteArray("presentation")));
}

void TestKnowledgeQueryModel::savedViewsCrudAndScope()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    KnowledgeService service(dir.filePath(QStringLiteral("knowledge.sqlite")));
    QTRY_VERIFY(service.ready());
    QSignalSpy finished(&service, &KnowledgeService::operationFinished);
    int operations = 0;
    service.saveView({{QStringLiteral("name"), QStringLiteral("Base")},
                      {QStringLiteral("view_type"), QStringLiteral("list")}});
    QVERIFY(waitForOperation(finished, ++operations));

    SavedViewsModel model(&service);
    QTRY_COMPARE(model.count(), 1);

    model.saveView({{QStringLiteral("name"), QStringLiteral("Due soon")},
                    {QStringLiteral("view_type"), QStringLiteral("calendar")},
                    {QStringLiteral("scope"), QStringLiteral("folder")},
                    {QStringLiteral("presentation"),
                     QVariantMap({{QStringLiteral("group"), QStringLiteral("due")}})}});
    QTRY_COMPARE(model.count(), 2);
    int dueRow = -1;
    int baseRow = -1;
    for (int row = 0; row < model.count(); ++row) {
        const QString name =
            model.data(model.index(row, 0), SavedViewsModel::NameRole).toString();
        if (name == QStringLiteral("Due soon")) dueRow = row;
        if (name == QStringLiteral("Base")) baseRow = row;
    }
    QVERIFY(dueRow >= 0);
    QVERIFY(baseRow >= 0);
    QCOMPARE(model.data(model.index(dueRow, 0), SavedViewsModel::ScopeRole).toString(),
             QStringLiteral("folder"));
    QCOMPARE(model.data(model.index(dueRow, 0), SavedViewsModel::PresentationRole).toMap()
                 .value(QStringLiteral("group")).toString(),
             QStringLiteral("due"));

    const QString baseId =
        model.data(model.index(baseRow, 0), SavedViewsModel::ViewIdRole).toString();
    QVERIFY(!baseId.isEmpty());
    model.saveView({{QStringLiteral("view_id"), baseId},
                    {QStringLiteral("name"), QStringLiteral("Base renamed")},
                    {QStringLiteral("view_type"), QStringLiteral("gallery")},
                    {QStringLiteral("scope"), QStringLiteral("all")}});
    QTRY_VERIFY(model.data(model.index(model.rowForId(baseId), 0),
                           SavedViewsModel::NameRole).toString()
                == QStringLiteral("Base renamed"));
    QCOMPARE(model.count(), 2);
    QCOMPARE(model.data(model.index(model.rowForId(baseId), 0),
                        SavedViewsModel::ScopeRole).toString(),
             QStringLiteral("all"));
    QCOMPARE(model.data(model.index(model.rowForId(baseId), 0),
                        SavedViewsModel::ViewTypeRole).toString(),
             QStringLiteral("gallery"));

    model.removeView(baseId);
    QTRY_COMPARE(model.count(), 1);
    QCOMPARE(model.rowForId(baseId), -1);
    QVERIFY(model.error().isEmpty());
}

void TestKnowledgeQueryModel::savedViewsFailureSurfacesError()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    KnowledgeService service(dir.filePath(QStringLiteral("knowledge.sqlite")));
    QTRY_VERIFY(service.ready());
    QSignalSpy finished(&service, &KnowledgeService::operationFinished);
    int operations = 0;
    service.saveView({{QStringLiteral("name"), QStringLiteral("Base")},
                      {QStringLiteral("view_type"), QStringLiteral("list")}});
    QVERIFY(waitForOperation(finished, ++operations));

    SavedViewsModel model(&service);
    QTRY_COMPARE(model.count(), 1);
    QSignalSpy errorChanged(&model, &SavedViewsModel::errorChanged);

    const int invalidSave = model.saveView({{QStringLiteral("name"), QStringLiteral("Broken")},
                                            {QStringLiteral("view_type"),
                                             QStringLiteral("timeline")}});
    QVERIFY(invalidSave > 0);
    QTRY_VERIFY(!model.error().isEmpty());
    QVERIFY(model.error().contains(QStringLiteral("view type"), Qt::CaseInsensitive));
    QVERIFY(errorChanged.count() >= 1);
    QCOMPARE(model.count(), 1);
    QCOMPARE(model.data(model.index(0, 0), SavedViewsModel::NameRole).toString(),
             QStringLiteral("Base"));

    const int missingDelete = model.removeView(QStringLiteral("no-such-view"));
    QVERIFY(missingDelete > 0);
    QTRY_VERIFY(model.error().contains(QStringLiteral("no saved view"),
                                       Qt::CaseInsensitive));
    QCOMPARE(model.count(), 1);
    QCOMPARE(model.data(model.index(0, 0), SavedViewsModel::NameRole).toString(),
             QStringLiteral("Base"));

    // The model remains usable after both failures.
    model.saveView({{QStringLiteral("name"), QStringLiteral("Recovered")},
                    {QStringLiteral("view_type"), QStringLiteral("gallery")}});
    QTRY_COMPARE(model.count(), 2);
    QTRY_VERIFY(model.error().isEmpty());
    QVERIFY(model.rowForId(model.data(model.index(1, 0),
                                      SavedViewsModel::ViewIdRole).toString()) >= 0);
}

void TestKnowledgeQueryModel::savedViewsSignalPropagationAndActiveState()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    KnowledgeService service(dir.filePath(QStringLiteral("knowledge.sqlite")));
    QTRY_VERIFY(service.ready());
    QSignalSpy finished(&service, &KnowledgeService::operationFinished);
    int operations = 0;
    service.saveView({{QStringLiteral("name"), QStringLiteral("One")},
                      {QStringLiteral("view_type"), QStringLiteral("list")}});
    QVERIFY(waitForOperation(finished, ++operations));

    SavedViewsModel model(&service);
    QTRY_COMPARE(model.count(), 1);
    QSignalSpy activeChanged(&model, &SavedViewsModel::activeViewIdChanged);
    QSignalSpy modifiedChanged(&model, &SavedViewsModel::modifiedChanged);
    const QString id = model.data(model.index(0, 0), SavedViewsModel::ViewIdRole).toString();

    model.setActiveViewId(id);
    QCOMPARE(model.activeViewId(), id);
    QCOMPARE(activeChanged.count(), 1);
    model.setModified(true);
    QVERIFY(model.modified());
    QCOMPARE(modifiedChanged.count(), 1);

    // An external save still reaches the model list through savedViewsChanged.
    service.saveView({{QStringLiteral("name"), QStringLiteral("Two")},
                      {QStringLiteral("view_type"), QStringLiteral("board")}});
    QVERIFY(waitForOperation(finished, ++operations));
    QTRY_COMPARE(model.count(), 2);

    model.saveView({{QStringLiteral("view_id"), id},
                    {QStringLiteral("name"), QStringLiteral("Renamed while filters are dirty")},
                    {QStringLiteral("view_type"), QStringLiteral("list")}}, false);
    QTRY_COMPARE(model.data(model.index(model.rowForId(id), 0),
                            SavedViewsModel::NameRole).toString(),
                 QStringLiteral("Renamed while filters are dirty"));
    QVERIFY(model.modified());

    model.saveView({{QStringLiteral("view_id"), id},
                    {QStringLiteral("name"), QStringLiteral("One updated")},
                    {QStringLiteral("view_type"), QStringLiteral("list")}}, true);
    QTRY_VERIFY(!model.modified());
    QTRY_COMPARE(model.data(model.index(model.rowForId(id), 0),
                            SavedViewsModel::NameRole).toString(),
                 QStringLiteral("One updated"));

    model.removeView(id);
    QTRY_COMPARE(model.count(), 1);
    QVERIFY(model.activeViewId().isEmpty());
}

QTEST_GUILESS_MAIN(TestKnowledgeQueryModel)
#include "tst_knowledgequerymodel.moc"

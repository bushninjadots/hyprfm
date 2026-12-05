// Knowledge inspector (Task 5): the pane and its editors against a stub of the
// async "knowledge" service, plus the Main.qml wiring (Ctrl+I, Ctrl+Shift+I,
// Esc focus return, read-only gating) in the whole-window harness.
//
// Edits are deliberately not UndoManager steps (it is file-operation-only), so
// nothing here asserts an undo step: a bulk edit is one service request per
// path and one "applied to N files" line.
#include <QTest>
#include <QAbstractListModel>
#include <QDir>
#include <QFileInfo>
#include <QSignalSpy>
#include <QTimer>
#include <QImage>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QQmlExpression>
#include <QQmlContext>
#include <QQmlListReference>
#include <QQmlComponent>
#include <QQmlApplicationEngine>
#include <QQuickStyle>
#include <QQuickWindow>
#include "viewharness.h"
#include "models/knowledgequerymodel.h"
#include "models/bookmarkmodel.h"
#include "models/devicemodel.h"
#include "models/recentfilesmodel.h"
#include "models/searchproxymodel.h"
#include "models/searchresultsmodel.h"
#include "models/tablistmodel.h"
#include "providers/iconprovider.h"
#include "providers/pdfpreviewprovider.h"
#include "providers/thumbnailprovider.h"
#include "services/clipboardmanager.h"
#include "services/dependencychecker.h"
#include "services/diskusageservice.h"
#include "services/draghelper.h"
#include "services/fileoperations.h"
#include "services/metadataextractor.h"
#include "services/previewservice.h"
#include "services/remoteaccessservice.h"
#include "services/rcloneservice.h"
#include "services/runtimefeaturesservice.h"
#include "services/searchservice.h"
#include "services/sessionstate.h"
#include "services/undomanager.h"

// Replaces only the undo facade in the whole-window test so destructive
// shortcuts can be observed without performing filesystem operations.
class UndoManagerProbe : public QObject
{
    Q_OBJECT
    Q_PROPERTY(bool canUndo READ canUndo NOTIFY stackChanged)
    Q_PROPERTY(bool canRedo READ canRedo NOTIFY stackChanged)
public:
    bool canUndo() const { return false; }
    bool canRedo() const { return false; }
    int trashCalls = 0;
    QStringList trashedPaths;

    Q_INVOKABLE int trashFiles(const QStringList &paths)
    {
        ++trashCalls;
        trashedPaths = paths;
        return trashCalls;
    }
    Q_INVOKABLE int copyResolvedItems(const QVariantList &) { return -1; }
    Q_INVOKABLE int moveResolvedItems(const QVariantList &) { return -1; }
    Q_INVOKABLE bool rename(const QString &, const QString &) { return false; }
    Q_INVOKABLE void createFolder(const QString &, const QString &) {}
    Q_INVOKABLE void createFile(const QString &, const QString &) {}
    Q_INVOKABLE void undo() {}
    Q_INVOKABLE void redo() {}

signals:
    void stackChanged();
};

// Same QML surface as KnowledgeService; answers asynchronously like the real
// worker, keeps rows in memory and records every write.
class KnowledgeStub : public QObject
{
    Q_OBJECT
    Q_PROPERTY(bool ready READ ready NOTIFY databaseReadyChanged)
    Q_PROPERTY(QString error READ error NOTIFY databaseErrorChanged)

public:
    bool m_ready = true;
    QString m_error;
    QHash<QString, QVariantMap> rows;
    QVariantList definitions;
    QStringList calls;
    QSet<QString> failPaths;
    int knowledgeRequests = 0;
    int nextId = 0;

    bool ready() const { return m_ready; }
    QString error() const { return m_error; }
    Q_INVOKABLE QString pathKeyFor(const QString &path) const
    {
        const QFileInfo info(path);
        const QString canonical = info.canonicalFilePath();
        return QDir::cleanPath(canonical.isEmpty() ? info.absoluteFilePath() : canonical);
    }
    void setReady(bool ready, const QString &error = {})
    {
        m_ready = ready;
        m_error = error;
        emit databaseErrorChanged();
        emit databaseReadyChanged();
    }

    QVariantMap &row(const QString &path)
    {
        if (!rows.contains(path)) {
            rows.insert(path, QVariantMap{{"known", true}, {"path", path}, {"pathKey", path},
                                          {"rating", 0}, {"tags", QVariantList()},
                                          {"tag_names", QVariantList()}, {"values", QVariantMap()},
                                          {"pageCount", 0}, {"missing", false}});
        }
        return rows[path];
    }
    void addTagTo(const QString &path, const QString &tag, int slot)
    {
        QVariantMap &r = row(path);
        QVariantList tags = r.value("tags").toList();
        tags << QVariantMap{{"tag_id", "t-" + tag.toLower()}, {"name", tag}, {"color_slot", slot < 0 ? 2 : slot}};
        QVariantList names = r.value("tag_names").toList();
        names << tag;
        r["tags"] = tags;
        r["tag_names"] = names;
    }
    void setValueOn(const QString &path, const QString &key, const QVariant &value)
    {
        QVariantMap &r = row(path);
        QVariantMap values = r.value("values").toMap();
        if (value.isValid() && !value.isNull())
            values[key] = value;
        else
            values.remove(key);
        r["values"] = values;
    }
    int callCount(const QString &prefix) const
    {
        return int(std::count_if(calls.cbegin(), calls.cend(),
                                 [&](const QString &c) { return c.startsWith(prefix); }));
    }
    QStringList relinkCalls;
    Q_INVOKABLE int relinkFile(const QString &oldPath, const QString &newPath)
    {
        relinkCalls << oldPath + "|" + newPath;
        calls << QStringLiteral("relinkFile|%1|%2").arg(oldPath, newPath);
        return ++nextId;
    }

    Q_INVOKABLE int setRating(const QString &path, int rating)
    {
        return write(path, QStringLiteral("setRating|%1|%2").arg(path).arg(rating),
                     [=] { row(path)["rating"] = rating; });
    }
    Q_INVOKABLE int addTag(const QString &path, const QString &tag, int slot = -1)
    {
        return write(path, QStringLiteral("addTag|%1|%2").arg(path, tag), [=] { addTagTo(path, tag, slot); });
    }
    Q_INVOKABLE int removeTag(const QString &path, const QString &tag)
    {
        return write(path, QStringLiteral("removeTag|%1|%2").arg(path, tag), [=] {
            QVariantMap &r = row(path);
            QVariantList tags, names;
            for (const QVariant &t : r.value("tags").toList())
                if (t.toMap().value("name").toString().compare(tag, Qt::CaseInsensitive) != 0) {
                    tags << t;
                    names << t.toMap().value("name");
                }
            r["tags"] = tags;
            r["tag_names"] = names;
        });
    }
    Q_INVOKABLE int setTagColor(const QString &tagId, int slot)
    {
        return write({}, QStringLiteral("setTagColor|%1|%2").arg(tagId).arg(slot), [] {});
    }
    Q_INVOKABLE int defineProperty(const QString &key, const QString &label, const QString &type,
                                   const QVariantList &options = {})
    {
        return write({}, QStringLiteral("defineProperty|%1|%2").arg(key, type), [=] {
            for (QVariant &d : definitions)
                if (d.toMap().value("key") == key) {
                    d = QVariantMap{{"key", key}, {"label", label}, {"value_type", type}, {"options", options}};
                    return;
                }
            definitions << QVariantMap{{"key", key}, {"label", label}, {"value_type", type}, {"options", options}};
        });
    }
    Q_INVOKABLE int setValue(const QString &path, const QString &key, const QVariant &value)
    {
        const QString shown = value.isValid() && !value.isNull() ? value.toString() : QStringLiteral("<clear>");
        return write(path, QStringLiteral("setValue|%1|%2|%3").arg(path, key, shown),
                     [=] { setValueOn(path, key, value); });
    }
    // Pages with a version, like the store's pages.updated_ms.
    QHash<QString, QPair<QString, qint64>> pages;
    qint64 clock = 1000;
    int pageRequests = 0;
    void externalSave(const QString &path, const QString &markdown) { pages[path] = {markdown, ++clock}; }
    // Conditional like the store (R23a): the version check and the write happen
    // together at call time; the answer arrives later (saveDelayMs) like a worker's.
    int saveDelayMs = 0;
    Q_INVOKABLE int savePage(const QString &path, const QString &markdown, qint64 expected = -1)
    {
        const int id = ++nextId;
        const qint64 stored = pages.contains(path) ? pages[path].second : 0;
        QVariantMap result{{"path", path}};
        bool ok = true;
        if (failPaths.contains(path)) {
            ok = false;
            calls << QStringLiteral("savePageFailed|%1").arg(path);
            result.insert({{"status", "failed"}, {"updated_ms", 0}, {"markdown", QString()}, {"error", "disk full"}});
        } else if (expected >= 0 && stored != expected) {
            ok = false;
            calls << QStringLiteral("conflict|%1|%2").arg(path, markdown);
            result.insert({{"status", "conflict"}, {"updated_ms", stored}, {"markdown", pages.value(path).first}, {"error", "conflict"}});
        } else {
            calls << QStringLiteral("savePage|%1|%2").arg(path, markdown);
            pages[path] = {markdown, ++clock};
            result.insert({{"status", "saved"}, {"updated_ms", clock}, {"markdown", QString()}, {"error", QString()}});
        }
        QTimer::singleShot(saveDelayMs, this, [=] {
            emit pageSaved(id, result);
            emit operationFinished(id, ok, ok ? QString() : result.value("error").toString());
        });
        return id;
    }
    Q_INVOKABLE int requestPage(const QString &path)
    {
        const int id = ++nextId;
        ++pageRequests;
        const bool exists = pages.contains(path);
        const QVariantMap page{{"path", path}, {"markdown", exists ? pages[path].first : QString()},
                               {"updated_ms", exists ? pages[path].second : qint64(0)}, {"exists", exists}};
        QTimer::singleShot(0, this, [=] { emit pageReady(id, page); });
        return id;
    }
    Q_INVOKABLE int requestKnowledge(const QStringList &paths)
    {
        const int id = ++nextId;
        ++knowledgeRequests;
        QVariantList out;
        for (const QString &p : paths)
            out << row(p);
        QTimer::singleShot(0, this, [=] { emit knowledgeBatchReady(id, out); });
        return id;
    }
    Q_INVOKABLE int requestPropertyDefinitions()
    {
        const int id = ++nextId;
        const QVariantList out = definitions;
        QTimer::singleShot(0, this, [=] { emit definitionsReady(id, out); });
        return id;
    }
    Q_INVOKABLE int requestSavedViews()
    {
        const int id = ++nextId;
        QTimer::singleShot(0, this, [=] { emit savedViewsReady(id, {}); });
        return id;
    }

signals:
    void fileKnowledgeChanged(const QString &pathKey);
    void savedViewsChanged();
    void propertyDefinitionsChanged();
    void databaseReadyChanged();
    void databaseErrorChanged();
    void operationFinished(int requestId, bool ok, const QString &error);
    void knowledgeBatchReady(int requestId, const QVariantList &rows);
    void savedViewsReady(int requestId, const QVariantList &rows);
    void definitionsReady(int requestId, const QVariantList &rows);
    void pageReady(int requestId, const QVariantMap &page);
    void pageSaved(int requestId, const QVariantMap &result);

private:
    int write(const QString &path, const QString &call, const std::function<void()> &apply)
    {
        const int id = ++nextId;
        calls << call;
        const bool ok = !failPaths.contains(path);
        if (ok)
            apply();
        QTimer::singleShot(0, this, [=] {
            emit operationFinished(id, ok, ok ? QString() : QStringLiteral("disk full"));
        });
        return id;
    }
};

class SavedViewsStub : public QAbstractListModel
{
    Q_OBJECT
    Q_PROPERTY(int count READ count NOTIFY countChanged)
    Q_PROPERTY(QString activeViewId READ activeViewId WRITE setActiveViewId NOTIFY activeViewIdChanged)
    Q_PROPERTY(bool modified READ modified WRITE setModified NOTIFY modifiedChanged)
public:
    QList<QVariantMap> rows;
    QString removedId;
    int removeCalls = 0;
    int saveCalls = 0;
    QList<bool> saveClearModifiedFlags;
    int nextId = 100;
    QString active;
    bool dirty = false;

    int count() const { return rows.size(); }
    int rowCount(const QModelIndex &parent = {}) const override
    {
        return parent.isValid() ? 0 : rows.size();
    }
    QVariant data(const QModelIndex &index, int role) const override
    {
        if (!index.isValid() || index.row() < 0 || index.row() >= rows.size()) return {};
        const QVariantMap row = rows.at(index.row());
        switch (role) {
        case Qt::DisplayRole: return row.value("name");
        case Qt::UserRole + 1: return row.value("view_id");
        case Qt::UserRole + 2: return row.value("name");
        case Qt::UserRole + 3: return row.value("view_type");
        case Qt::UserRole + 4: return row.value("scope");
        case Qt::UserRole + 5: return row.value("query");
        case Qt::UserRole + 6: return row.value("presentation");
        case Qt::UserRole + 7: return row.value("sort_order");
        default: return {};
        }
    }
    QHash<int, QByteArray> roleNames() const override
    {
        return {{Qt::UserRole + 1, "viewId"}, {Qt::UserRole + 2, "name"},
                {Qt::UserRole + 3, "viewType"}, {Qt::UserRole + 4, "scope"},
                {Qt::UserRole + 5, "query"}, {Qt::UserRole + 6, "presentation"},
                {Qt::UserRole + 7, "sortOrder"}};
    }
    QString activeViewId() const { return active; }
    void setActiveViewId(const QString &id) { if (active == id) return; active = id; emit activeViewIdChanged(); }
    bool modified() const { return dirty; }
    void setModified(bool value) { if (dirty == value) return; dirty = value; emit modifiedChanged(); }
    Q_INVOKABLE QVariantMap view(int row) const { return row >= 0 && row < rows.size() ? rows.at(row) : QVariantMap{}; }
    Q_INVOKABLE int rowForId(const QString &id) const
    {
        for (int i = 0; i < rows.size(); ++i)
            if (rows.at(i).value("view_id").toString() == id) return i;
        return -1;
    }
    Q_INVOKABLE int saveView(const QVariantMap &, bool clearModifiedOnSuccess = true)
    {
        ++saveCalls;
        saveClearModifiedFlags.append(clearModifiedOnSuccess);
        return ++nextId;
    }
    Q_INVOKABLE int removeView(const QString &id)
    {
        ++removeCalls;
        removedId = id;
        const int row = rowForId(id);
        if (row >= 0) {
            beginRemoveRows({}, row, row);
            rows.removeAt(row);
            endRemoveRows();
            emit countChanged();
        }
        return ++nextId;
    }
    Q_INVOKABLE void reload() { ++reloadCalls; }
    int reloadCalls = 0;
signals:
    void countChanged();
    void activeViewIdChanged();
    void modifiedChanged();
};

class QueryModelStub : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QVariantMap query READ query WRITE setQuery NOTIFY queryChanged)
    Q_PROPERTY(QString viewType READ viewType WRITE setViewType NOTIFY viewTypeChanged)
public:
    QVariantMap query() const { return m_query; }
    void setQuery(const QVariantMap &value) { if (m_query == value) return; m_query = value; emit queryChanged(); }
    QString viewType() const { return m_viewType; }
    void setViewType(const QString &value) { if (m_viewType == value) return; m_viewType = value; emit viewTypeChanged(); }
    Q_INVOKABLE void refresh() { ++refreshes; }
    int refreshes = 0;
signals:
    void queryChanged();
    void viewTypeChanged();
    void rowInvalidated(int row);
private:
    QVariantMap m_query;
    QString m_viewType = "list";
};

// QTest::keyClicks() only exists for widgets.
static void typeText(QWindow *window, const QString &text)
{
    for (const QChar c : text)
        QTest::keyClick(window, c.toLatin1());
}

// True when any rendered Text in the tree contains `needle`.
static bool renderedTextContains(QQuickItem *item, const QString &needle)
{
    if (item->property("text").toString().contains(needle))
        return true;
    for (QQuickItem *child : item->childItems())
        if (renderedTextContains(child, needle))
            return true;
    return false;
}

static QVariantMap textDef(const QString &key, const QString &label, const QString &type,
                           const QVariantList &options = {})
{
    return {{"key", key}, {"label", label}, {"value_type", type}, {"options", options}};
}

// Fails loudly if the pane ever calls the blocking extract(); answers
// extractAsync() late, like a slow ffprobe would.
class MetadataStub : public QObject
{
    Q_OBJECT
public:
    int blockingCalls = 0;
    QStringList asyncPaths;
    int nextId = 0;
    Q_INVOKABLE QVariantMap extract(const QString &)
    {
        ++blockingCalls;
        return {};
    }
    Q_INVOKABLE int extractAsync(const QString &path)
    {
        const int id = ++nextId;
        asyncPaths << path;
        QTimer::singleShot(150, this, [=] {
            emit metadataReady(id, path, QVariantMap{{"Camera", QStringLiteral("Test %1").arg(id)}});
        });
        return id;
    }
signals:
    void metadataReady(int requestId, const QString &path, const QVariantMap &metadata);
};

// Stands in for KnowledgeQueryModel: same role ids and names (taken from the
// real enum, so the views' role table is checked), same QML properties.
class QueryStub : public QAbstractListModel
{
    Q_OBJECT
    Q_PROPERTY(QVariantMap query MEMBER m_query NOTIFY queryChanged)
    Q_PROPERTY(QString viewType MEMBER m_viewType NOTIFY viewTypeChanged)
    Q_PROPERTY(bool loading MEMBER m_loading NOTIFY loadingChanged)
    Q_PROPERTY(QString error MEMBER m_error NOTIFY errorChanged)
    Q_PROPERTY(int count READ count NOTIFY countChanged)

public:
    QList<QVariantMap> list;
    QVariantMap m_query;
    QString m_viewType = QStringLiteral("list");
    bool m_loading = false;
    QString m_error;
    int refreshes = 0;

    QList<QVariantMap> rest;      // rows the "server" still holds; loadMore pages them in
    int pageSize = 200;
    int loadMores = 0;
    int count() const { return int(list.size() + rest.size()); }
    int rowCount(const QModelIndex &parent = {}) const override { return parent.isValid() ? 0 : int(list.size()); }
    QVariant data(const QModelIndex &index, int role) const override
    {
        if (!index.isValid() || index.row() >= list.size())
            return {};
        const QVariantMap &r = list.at(index.row());
        switch (role) {
        case KnowledgeQueryModel::PathRole: return r.value("path");
        case KnowledgeQueryModel::NameRole: return QFileInfo(r.value("path").toString()).fileName();
        case KnowledgeQueryModel::RatingRole: return r.value("rating", 0);
        case KnowledgeQueryModel::TagsRole: return r.value("tags", QVariantList());
        case KnowledgeQueryModel::ValuesRole: return r.value("values", QVariantMap());
        case KnowledgeQueryModel::MissingRole: return r.value("missing", false);
        case KnowledgeQueryModel::MimeTypeRole: return r.value("mime", QStringLiteral("text/plain"));
        case KnowledgeQueryModel::MTimeMsRole: return r.value("mtime", 0.0);
        case KnowledgeQueryModel::IsDirRole: return r.value("is_dir", false);
        default: return {};
        }
    }
    QHash<int, QByteArray> roleNames() const override
    {
        return {{KnowledgeQueryModel::PathRole, "path"}, {KnowledgeQueryModel::NameRole, "name"},
                {KnowledgeQueryModel::RatingRole, "rating"}, {KnowledgeQueryModel::TagsRole, "tags"},
                {KnowledgeQueryModel::ValuesRole, "values"}, {KnowledgeQueryModel::MissingRole, "missing"},
                {KnowledgeQueryModel::MimeTypeRole, "mimeType"}, {KnowledgeQueryModel::MTimeMsRole, "mtimeMs"},
                {KnowledgeQueryModel::IsDirRole, "isDir"}};
    }
    void setRows(const QList<QVariantMap> &rows)
    {
        beginResetModel();
        list = rows;
        endResetModel();
        emit countChanged();
    }
    // Mirrors a write into the rows, as fileKnowledgeChanged would.
    void applyValue(const QString &path, const QString &key, const QVariant &value)
    {
        for (int i = 0; i < list.size(); ++i) {
            if (list[i].value("path").toString() != path)
                continue;
            QVariantMap values = list[i].value("values").toMap();
            if (value.isNull()) values.remove(key); else values[key] = value;
            list[i]["values"] = values;
            emit dataChanged(index(i, 0), index(i, 0));
        }
    }
    Q_INVOKABLE void refresh() { ++refreshes; }
    Q_INVOKABLE void loadMore()
    {
        ++loadMores;
        const int n = int(qMin<qsizetype>(pageSize, rest.size()));
        if (n <= 0)
            return;
        beginInsertRows({}, int(list.size()), int(list.size()) + n - 1);
        for (int i = 0; i < n; ++i)
            list << rest.takeFirst();
        endInsertRows();
    }
    bool canFetchMore(const QModelIndex &parent) const override { return !parent.isValid() && !rest.isEmpty(); }
    void fetchMore(const QModelIndex &parent) override { if (!parent.isValid()) loadMore(); }
    // A row arriving from elsewhere (fileKnowledgeChanged / another page).
    void appendRow(const QVariantMap &row)
    {
        beginInsertRows({}, int(list.size()), int(list.size()));
        list << row;
        endInsertRows();
        emit countChanged();
    }

signals:
    void queryChanged();
    void viewTypeChanged();
    void loadingChanged();
    void errorChanged();
    void countChanged();
};

class TestKnowledgeViews : public QObject
{
    Q_OBJECT

    // The pane on its own, with the stub as its service.
    struct Pane {
        ViewHarness h;
        KnowledgeStub stub;
        MetadataStub metadata;
        SessionState session;
        QQuickItem *root = nullptr;
        QStringList paths;

        bool load(int fileCount = 1)
        {
            QStringList names;
            for (int i = 0; i < fileCount; ++i)
                names << QStringLiteral("f%1.txt").arg(i, 2, 10, QLatin1Char('0'));
            h.files.createFiles(names);
            for (const QString &n : names)
                paths << h.files.path() + "/" + n;
            h.extraContext = [this](QQmlContext *ctx) {
                ctx->setContextProperty("metadataExtractor", &metadata);
                ctx->setContextProperty("sessionState", &session);
            };
            if (!h.load(QStringLiteral("src/qml/knowledge/KnowledgeFilePane.qml"), "harnessModel"))
                return false;
            root = h.view.rootObject();
            return root != nullptr;
        }
        void start()
        {
            root->setProperty("service", QVariant::fromValue(static_cast<QObject *>(&stub)));
            QVariantList list;
            for (const QString &p : paths)
                list << p;
            root->setProperty("paths", list);
        }
        bool loaded() const { return root->property("rows").toList().size() == paths.size(); }
        QQuickItem *item(const QString &name) { return h.item(name); }
        QString status() const
        {
            QQuickItem *s = ViewHarness::findItem(root, QStringLiteral("inspectorStatus"));
            return s ? s->property("text").toString() : QString();
        }
    };

    static bool inside(QQuickItem *item, QQuickItem *ancestor)
    {
        for (QQuickItem *p = item; p; p = p->parentItem())
            if (p == ancestor)
                return true;
        return false;
    }

    static QString accessibleName(QQuickItem *item)
    {
        QQmlContext *ctx = qmlContext(item);
        if (!ctx)
            return {};
        QQmlExpression expr(ctx, item, QStringLiteral("Accessible.name"));
        return expr.evaluate().toString();
    }

private slots:
    void testSingleFileShowsStoredKnowledge()
    {
        Pane p;
        QVERIFY(p.load(1));
        p.stub.row(p.paths[0])["rating"] = 3;
        p.stub.addTagTo(p.paths[0], "work", 4);
        p.stub.definitions << textDef("notes", "Notes", "text");
        p.stub.setValueOn(p.paths[0], "notes", "draft");
        p.start();
        QTRY_VERIFY(p.loaded());

        QQuickItem *rating = p.item("inspectorRating");
        QVERIFY(rating);
        QCOMPARE(rating->property("value").toInt(), 3);
        QCOMPARE(rating->property("valueText").toString(), QStringLiteral("3 of 5"));
        QVERIFY(p.item("tagChip_work"));
        QTRY_VERIFY(p.item("inspectorProperty_notes"));
        QCOMPARE(p.item("inspectorProperty_notes")->property("value").toString(), QStringLiteral("draft"));
        QCOMPARE(p.item("inspectorTitle")->property("text").toString(), QStringLiteral("f00.txt"));
    }

    void testManyFilesShowMixedValues()
    {
        Pane p;
        QVERIFY(p.load(2));
        p.stub.row(p.paths[0])["rating"] = 2;
        p.stub.row(p.paths[1])["rating"] = 4;
        p.stub.addTagTo(p.paths[0], "draft", 1);
        p.stub.definitions << textDef("notes", "Notes", "text");
        p.stub.setValueOn(p.paths[0], "notes", "a");
        p.stub.setValueOn(p.paths[1], "notes", "b");
        p.start();
        QTRY_VERIFY(p.loaded());

        QCOMPARE(p.item("inspectorTitle")->property("text").toString(), QStringLiteral("2 items"));
        QQuickItem *rating = p.item("inspectorRating");
        QVERIFY(rating->property("mixed").toBool());
        QCOMPARE(rating->property("valueText").toString(), QStringLiteral("Mixed"));
        QTRY_VERIFY(p.item("inspectorProperty_notes"));
        QVERIFY(p.item("inspectorProperty_notes")->property("mixed").toBool());
        QQuickItem *chip = p.item("tagChip_draft");
        QVERIFY(chip);
        QVERIFY(accessibleName(chip).contains(QStringLiteral("on 1 of 2 files")));
    }

    void testRatingKeysEditEveryFileAndReportOnce()
    {
        Pane p;
        QVERIFY(p.load(12));
        p.start();
        QTRY_VERIFY(p.loaded());
        QQuickItem *rating = p.item("inspectorRating");
        rating->forceActiveFocus();
        QTest::keyClick(&p.h.view, Qt::Key_4);

        QCOMPARE(p.stub.callCount("setRating|"), 12);
        for (const QString &path : p.paths)
            QVERIFY(p.stub.calls.contains(QStringLiteral("setRating|%1|4").arg(path)));
        QTRY_COMPARE(p.status(), QStringLiteral("Rating applied to 12 files"));
        QTRY_COMPARE(rating->property("value").toInt(), 4);

        // Clicking the current value clears it; 0 also clears from the keyboard.
        QTest::keyClick(&p.h.view, Qt::Key_0);
        QCOMPARE(p.stub.callCount("setRating|"), 24);
        QVERIFY(p.stub.calls.last().endsWith(QStringLiteral("|0")));
    }

    void testFailedWriteRevertsAndSaysSo()
    {
        Pane p;
        QVERIFY(p.load(3));
        p.stub.failPaths.insert(p.paths[1]);
        p.start();
        QTRY_VERIFY(p.loaded());
        p.item("inspectorRating")->forceActiveFocus();
        QTest::keyClick(&p.h.view, Qt::Key_5);
        QTRY_VERIFY(p.status().startsWith(QStringLiteral("[!] Couldn't save rating on 1 of 3 files")));
        // The refresh after the batch shows the stored truth: mixed, not 5.
        QTRY_VERIFY(p.item("inspectorRating")->property("mixed").toBool());
    }

    void testTagInputAddsAndRemovesWithKeys()
    {
        Pane p;
        QVERIFY(p.load(2));
        p.stub.addTagTo(p.paths[0], "work", 0);
        p.stub.addTagTo(p.paths[1], "work", 0);
        p.start();
        QTRY_VERIFY(p.loaded());

        QQuickItem *input = p.item("tagInput");
        QVERIFY(input);
        input->forceActiveFocus();
        typeText(&p.h.view, "urgent");
        QTest::keyClick(&p.h.view, Qt::Key_Return);
        QCOMPARE(p.stub.callCount("addTag|"), 2);
        QVERIFY(p.stub.calls.contains(QStringLiteral("addTag|%1|urgent").arg(p.paths[1])));
        QTRY_VERIFY(ViewHarness::findItem(p.root, QStringLiteral("tagChip_urgent")));
        QTRY_COMPARE(p.status(), QStringLiteral("Tag applied to 2 files"));

        // Backspace on the empty field selects the last chip, a second removes it.
        input->forceActiveFocus();
        QTest::keyClick(&p.h.view, Qt::Key_Backspace);
        QCOMPARE(p.stub.callCount("removeTag|"), 0);
        QTest::keyClick(&p.h.view, Qt::Key_Backspace);
        QCOMPARE(p.stub.callCount("removeTag|"), 2);
        QVERIFY(p.stub.calls.last().endsWith(QStringLiteral("|urgent")));
        QTRY_VERIFY(!ViewHarness::findItem(p.root, QStringLiteral("tagChip_urgent")));
    }

    void testStatusTextAndDateEdits()
    {
        Pane p;
        QVERIFY(p.load(1));
        p.stub.definitions << textDef("status", "Status", "enum",
                                      {QVariantMap{{"value", "todo"}, {"label", "To do"}, {"slot", 0}},
                                       QVariantMap{{"value", "done"}, {"label", "Done"}, {"slot", 1}}})
                           << textDef("notes", "Notes", "text")
                           << textDef("due", "Due", "date");
        p.start();
        QTRY_VERIFY(p.loaded());
        QTRY_VERIFY(p.item("inspectorProperty_due"));
        const QString path = p.paths[0];

        // Status: the row's commit() is what the dropdown's onSelected calls.
        QQuickItem *status = p.item("inspectorStatusRow");
        QVERIFY(status && status->isVisible());
        QMetaObject::invokeMethod(status, "commit", Q_ARG(QVariant, QVariant(QStringLiteral("done"))));
        QVERIFY(p.stub.calls.contains(QStringLiteral("setValue|%1|status|done").arg(path)));

        // Text: Enter edits, Enter commits.
        QQuickItem *notes = p.item("inspectorProperty_notes");
        notes->forceActiveFocus();
        QTest::keyClick(&p.h.view, Qt::Key_Return);
        typeText(&p.h.view, "hello");
        QTest::keyClick(&p.h.view, Qt::Key_Return);
        QVERIFY(p.stub.calls.contains(QStringLiteral("setValue|%1|notes|hello").arg(path)));
        QTRY_VERIFY(notes->hasActiveFocus());

        // Esc before commit reverts the field and sends nothing.
        const int before = p.stub.calls.size();
        QTest::keyClick(&p.h.view, Qt::Key_Return);
        typeText(&p.h.view, "zzz");
        QTest::keyClick(&p.h.view, Qt::Key_Escape);
        QCOMPARE(p.stub.calls.size(), before);
        QVERIFY(notes->hasActiveFocus());
        QTRY_COMPARE(notes->property("value").toString(), QStringLiteral("hello"));

        // Date: typed ISO commits as ISO; Up steps a day.
        QQuickItem *due = p.item("inspectorProperty_due");
        due->forceActiveFocus();
        QTest::keyClick(&p.h.view, Qt::Key_Return);
        typeText(&p.h.view, "2026-12-24");
        QTest::keyClick(&p.h.view, Qt::Key_Return);
        QVERIFY(p.stub.calls.contains(QStringLiteral("setValue|%1|due|2026-12-24").arg(path)));
        QTRY_COMPARE(due->property("value").toString(), QStringLiteral("2026-12-24"));
        QTest::keyClick(&p.h.view, Qt::Key_Return);
        QTest::keyClick(&p.h.view, Qt::Key_Up);
        QTest::keyClick(&p.h.view, Qt::Key_Return);
        QVERIFY(p.stub.calls.contains(QStringLiteral("setValue|%1|due|2026-12-25").arg(path)));

        // "+3d" is accepted too.
        QTest::keyClick(&p.h.view, Qt::Key_Return);
        QTest::keyClick(&p.h.view, Qt::Key_A, Qt::ControlModifier);
        typeText(&p.h.view, "+3d");
        QTest::keyClick(&p.h.view, Qt::Key_Return);
        const QString in3 = QDate::currentDate().addDays(3).toString(Qt::ISODate);
        QVERIFY(p.stub.calls.contains(QStringLiteral("setValue|%1|due|%2").arg(path, in3)));

        // Delete on a focused row clears the value.
        notes->forceActiveFocus();
        QTest::keyClick(&p.h.view, Qt::Key_Delete);
        QVERIFY(p.stub.calls.contains(QStringLiteral("setValue|%1|notes|<clear>").arg(path)));
    }

    // The text editor must be visible and sized while editing (the font is in
    // points, so font.pixelSize is -1), and grow with Shift+Enter lines.
    void testTextEditorIsVisibleAndGrowsWhileEditing()
    {
        Pane p;
        QVERIFY(p.load(1));
        p.stub.definitions << textDef("notes", "Notes", "text");
        p.start();
        QTRY_VERIFY(p.loaded());
        QTRY_VERIFY(p.item("inspectorProperty_notes"));
        QQuickItem *row = p.item("inspectorProperty_notes");
        const qreal idleHeight = row->height();
        row->forceActiveFocus();
        QTest::keyClick(&p.h.view, Qt::Key_Return);

        QQuickItem *editor = p.item("propertyTextEditor_notes");
        QVERIFY(editor);
        QTRY_VERIFY(editor->hasActiveFocus());
        QVERIFY(editor->isVisible());
        QQuickItem *flick = editor->parentItem() ? editor->parentItem()->parentItem() : nullptr;   // contentItem -> Flickable
        QVERIFY(flick);
        QTRY_VERIFY2(flick->height() >= editor->property("contentHeight").toReal(),
                     qPrintable(QStringLiteral("viewport %1 < one line %2").arg(flick->height())
                                .arg(editor->property("contentHeight").toReal())));
        QVERIFY(row->height() >= idleHeight);

        typeText(&p.h.view, "a");
        for (int i = 0; i < 3; ++i) {
            QTest::keyClick(&p.h.view, Qt::Key_Return, Qt::ShiftModifier);
            typeText(&p.h.view, "b");
        }
        QTRY_VERIFY2(row->height() > idleHeight * 2,
                     qPrintable(QStringLiteral("row %1 vs idle %2").arg(row->height()).arg(idleHeight)));
        // Past six lines it stops growing and scrolls.
        for (int i = 0; i < 10; ++i) {
            QTest::keyClick(&p.h.view, Qt::Key_Return, Qt::ShiftModifier);
            typeText(&p.h.view, "c");
        }
        QTRY_VERIFY(editor->property("contentHeight").toReal() > flick->height());
        QTest::keyClick(&p.h.view, Qt::Key_Return);
        QVERIFY(p.stub.calls.last().startsWith(QStringLiteral("setValue|%1|notes|a\nb").arg(p.paths[0])));
    }

    // Opening Metadata and changing the selection with it open must use
    // extractAsync() only; the pane stays responsive while it is pending.
    void testMetadataUsesTheAsyncExtractorOnly()
    {
        Pane p;
        QVERIFY(p.load(2));
        p.start();
        QTRY_VERIFY(p.loaded());
        QVariantList first{p.paths[0]};
        p.root->setProperty("paths", first);
        QTRY_COMPARE(p.root->property("rows").toList().size(), 1);

        QQuickItem *section = p.item("inspectorMetadataSection");
        QVERIFY(section);
        section->setProperty("expanded", true);
        QTRY_COMPARE(p.metadata.asyncPaths, QStringList{p.paths[0]});
        QVERIFY(p.root->property("metadataLoading").toBool());
        // Still responsive while the extractor works: a rating key goes through.
        p.item("inspectorRating")->forceActiveFocus();
        QTest::keyClick(&p.h.view, Qt::Key_2);
        QCOMPARE(p.stub.callCount("setRating|"), 1);
        QTRY_VERIFY(ViewHarness::findItem(p.root, QStringLiteral("inspectorMetaValue_Camera")));
        QCOMPARE(ViewHarness::findItem(p.root, QStringLiteral("inspectorMetaValue_Camera"))->property("text").toString(),
                 QStringLiteral("Test 1"));

        QVariantList second{p.paths[1]};
        p.root->setProperty("paths", second);
        QTRY_COMPARE(p.metadata.asyncPaths.size(), 2);
        QCOMPARE(p.metadata.asyncPaths.last(), p.paths[1]);
        auto camera = [&] {
            QQuickItem *v = ViewHarness::findItem(p.root, QStringLiteral("inspectorMetaValue_Camera"));
            return v ? v->property("text").toString() : QString();
        };
        QTRY_COMPARE(camera(), QStringLiteral("Test 2"));
        QCOMPARE(p.metadata.blockingCalls, 0);
    }

    // The real extractor answers on the GUI thread with the request id.
    void testRealExtractAsyncSignalsBack()
    {
        QTemporaryDir dir;
        const QString png = dir.filePath("p.png");
        QImage img(4, 3, QImage::Format_RGB32);
        img.fill(Qt::black);
        QVERIFY(img.save(png));
        MetadataExtractor extractor;
        QSignalSpy ready(&extractor, &MetadataExtractor::metadataReady);
        const int id = extractor.extractAsync(png);
        QTRY_COMPARE(ready.size(), 1);
        QCOMPARE(ready.first().at(0).toInt(), id);
        QCOMPARE(ready.first().at(1).toString(), png);
        QVERIFY(!ready.first().at(2).toMap().isEmpty());
    }

    void testAddPropertyDefinesAndFocusesTheNewRow()
    {
        Pane p;
        QVERIFY(p.load(1));
        p.start();
        QTRY_VERIFY(p.loaded());
        QMetaObject::invokeMethod(p.root, "addProperty", Q_ARG(QVariant, QStringLiteral("Shot on")),
                                  Q_ARG(QVariant, QStringLiteral("date")), Q_ARG(QVariant, QString()));
        QVERIFY(p.stub.calls.contains(QStringLiteral("defineProperty|shot_on|date")));
        // The pane reloads definitions on propertyDefinitionsChanged.
        emit p.stub.propertyDefinitionsChanged();
        QTRY_VERIFY(ViewHarness::findItem(p.root, QStringLiteral("inspectorProperty_shot_on")));
        QTRY_VERIFY(inside(p.h.view.activeFocusItem(), p.item("inspectorProperty_shot_on")));
    }

    void testEscLeavesEditorThenAsksForFocusReturn()
    {
        Pane p;
        QVERIFY(p.load(1));
        p.stub.definitions << textDef("notes", "Notes", "text");
        p.start();
        QTRY_VERIFY(p.loaded());
        QTRY_VERIFY(p.item("inspectorProperty_notes"));
        QSignalSpy dismiss(p.root, SIGNAL(dismissRequested()));

        QQuickItem *notes = p.item("inspectorProperty_notes");
        notes->forceActiveFocus();
        QTest::keyClick(&p.h.view, Qt::Key_Return);       // editing
        QTest::keyClick(&p.h.view, Qt::Key_Escape);       // leaves the editor
        QCOMPARE(dismiss.size(), 0);
        QVERIFY(notes->hasActiveFocus());
        QTest::keyClick(&p.h.view, Qt::Key_Escape);       // back to the view
        QCOMPARE(dismiss.size(), 1);

        p.item("inspectorRating")->forceActiveFocus();
        QTest::keyClick(&p.h.view, Qt::Key_Escape);
        QCOMPARE(dismiss.size(), 2);
    }

    void testEveryFocusableControlHasAnAccessibleName()
    {
        Pane p;
        QVERIFY(p.load(1));
        p.stub.addTagTo(p.paths[0], "work", 0);
        p.stub.definitions << textDef("status", "Status", "enum",
                                      {QVariantMap{{"value", "todo"}, {"label", "To do"}, {"slot", 0}}})
                           << textDef("notes", "Notes", "text") << textDef("count", "Count", "number")
                           << textDef("ok", "OK", "boolean") << textDef("due", "Due", "date");
        p.start();
        QTRY_VERIFY(p.loaded());
        QTRY_VERIFY(p.item("inspectorProperty_due"));

        QStringList unnamed;
        int focusable = 0;
        std::function<void(QQuickItem *)> walk = [&](QQuickItem *it) {
            if (!it->isVisible())
                return;
            if (it->activeFocusOnTab()) {
                ++focusable;
                if (accessibleName(it).trimmed().isEmpty())
                    unnamed << QStringLiteral("%1 (%2)").arg(it->objectName(), it->metaObject()->className());
            }
            for (QQuickItem *c : it->childItems())
                walk(c);
        };
        walk(p.root);
        QVERIFY2(focusable >= 8, qPrintable(QString::number(focusable)));
        QVERIFY2(unnamed.isEmpty(), qPrintable(unnamed.join(", ")));

        // Tab walks the pane without getting stuck in one control.
        p.item("tagInput")->forceActiveFocus();
        QSet<QQuickItem *> visited;
        for (int i = 0; i < 12; ++i) {
            visited.insert(p.h.view.activeFocusItem());
            QTest::keyClick(&p.h.view, Qt::Key_Tab);
        }
        QVERIFY(visited.size() >= 6);
    }

    void testNoColourLiteralsInTheNewQml()
    {
        const QStringList files = {
            "src/qml/knowledge/KnowledgeFilePane.qml", "src/qml/components/TagChipInput.qml",
            "src/qml/components/RatingControl.qml", "src/qml/components/PropertyRow.qml",
            "src/qml/components/DateField.qml", "src/qml/knowledge/PageEditor.qml"};
        const QRegularExpression literal(
            QStringLiteral(R"re(("#[0-9a-fA-F]{3,8}"|Qt\.(rgba|hsla|hsva|darker|lighter|tint)\s*\(|color:\s*"(?!transparent")[a-z]+"))re"));
        for (const QString &rel : files) {
            QFile f(QStringLiteral(TEST_SOURCE_DIR "/") + rel);
            QVERIFY2(f.open(QIODevice::ReadOnly), qPrintable(rel));
            const QString text = QString::fromUtf8(f.readAll());
            const auto m = literal.match(text);
            QVERIFY2(!m.hasMatch(), qPrintable(rel + ": " + m.captured(0)));
        }
        // The Main.qml block too.
        QFile main(QStringLiteral(TEST_SOURCE_DIR "/src/qml/Main.qml"));
        QVERIFY(main.open(QIODevice::ReadOnly));
        const QString mainText = QString::fromUtf8(main.readAll());
        const int from = mainText.indexOf(QStringLiteral("Knowledge inspector (Ctrl+I"));
        const int to = mainText.indexOf(QStringLiteral("sequence: config.shortcutMap[\"new_tab\"]"), from);
        QVERIFY(from > 0 && to > from);
        QVERIFY(!literal.match(mainText.mid(from, to - from)).hasMatch());
    }

    void testReadOnlyPaneSendsNothing()
    {
        Pane p;
        QVERIFY(p.load(1));
        p.stub.definitions << textDef("notes", "Notes", "text");
        p.root->setProperty("readOnly", true);
        p.root->setProperty("readOnlyReason", QStringLiteral("knowledge isn't stored for items in the trash"));
        p.start();
        QTRY_VERIFY(p.loaded());
        QTRY_VERIFY(p.item("inspectorProperty_notes"));

        QQuickItem *banner = p.item("inspectorReadOnlyBanner");
        QVERIFY(banner && banner->isVisible());
        p.item("inspectorRating")->forceActiveFocus();
        QTest::keyClick(&p.h.view, Qt::Key_4);
        QQuickItem *notes = p.item("inspectorProperty_notes");
        notes->forceActiveFocus();
        QTest::keyClick(&p.h.view, Qt::Key_Return);
        typeText(&p.h.view, "x");
        QTest::keyClick(&p.h.view, Qt::Key_Return);
        QTest::keyClick(&p.h.view, Qt::Key_Delete);
        QVERIFY(!p.item("tagInput")->isVisible());
        QVERIFY(!p.item("inspectorAddProperty")->isEnabled());
        QMetaObject::invokeMethod(p.root, "applyEdit", Q_ARG(QVariant, QStringLiteral("rating")), Q_ARG(QVariant, 2));
        QCOMPARE(p.stub.calls, QStringList());
    }

    void testUnavailableStoreDisablesEditing()
    {
        Pane p;
        QVERIFY(p.load(1));
        p.stub.setReady(false, QStringLiteral("the SQLite driver (QSQLITE) is not available"));
        p.start();
        QQuickItem *banner = p.item("inspectorReadOnlyBanner");
        QTRY_VERIFY(banner && banner->isVisible());
        QCOMPARE(p.stub.knowledgeRequests, 0);
        p.item("inspectorRating")->forceActiveFocus();
        QTest::keyClick(&p.h.view, Qt::Key_3);
        QCOMPARE(p.stub.calls, QStringList());

        p.stub.setReady(true);
        QTRY_VERIFY(p.loaded());
        QTRY_VERIFY(!banner->isVisible());
    }

    void testPropertyKeySelectionDrivesDropdownIndex()
    {
        ViewHarness h;
        QVERIFY(h.load(QStringLiteral("src/qml/components/FilterPanel.qml"), "viewModel"));
        QQuickItem *panel = h.view.rootObject();
        QVERIFY(panel);
        QQuickItem *propertyDropdown = h.item(QStringLiteral("filterPropertyKey"));
        QVERIFY(propertyDropdown);

        panel->setProperty("propertyDefinitions", QVariantList{
            QVariantMap{{"key", "status"}, {"label", "Status"}, {"value_type", "text"}},
            QVariantMap{{"key", "amount"}, {"label", "Amount"}, {"value_type", "number"}},
            QVariantMap{{"key", "enabled"}, {"label", "Enabled"}, {"value_type", "boolean"}}
        });
        // An empty key (and an unknown one) falls back to the first row.
        QTRY_COMPARE(propertyDropdown->property("currentIndex").toInt(), 0);

        panel->setProperty("propertyKey", QStringLiteral("enabled"));
        QTRY_COMPARE(propertyDropdown->property("currentIndex").toInt(), 2);
        panel->setProperty("propertyKey", QStringLiteral("amount"));
        QTRY_COMPARE(propertyDropdown->property("currentIndex").toInt(), 1);
        panel->setProperty("propertyKey", QStringLiteral("missing"));
        QTRY_COMPARE(propertyDropdown->property("currentIndex").toInt(), 0);
    }

    void testInspectorSectionStateRestoresAndPersists()
    {
        Pane p;
        p.session.setInspectorSections(QStringLiteral("{\"Tags\":false,\"Metadata\":true}"));
        QVERIFY(p.load(1));
        p.start();
        QQuickItem *tags = p.item(QStringLiteral("inspectorSection:Tags"));
        QQuickItem *metadata = p.item(QStringLiteral("inspectorMetadataSection"));
        QVERIFY(tags);
        QVERIFY(metadata);
        QTRY_COMPARE(tags->property("expanded").toBool(), false);
        QCOMPARE(metadata->property("expanded").toBool(), true);

        metadata->setProperty("expanded", false);
        QTRY_VERIFY_WITH_TIMEOUT([&] {
            const QJsonDocument doc = QJsonDocument::fromJson(p.session.inspectorSections().toUtf8());
            return doc.isObject() && doc.object().value("Metadata").toBool(true) == false;
        }(), 2000);

        // A fresh pane reads the same map back before its first frame.
        Pane restored;
        restored.session.setInspectorSections(p.session.inspectorSections());
        QVERIFY(restored.load(1));
        restored.start();
        QQuickItem *restoredTags = restored.item(QStringLiteral("inspectorSection:Tags"));
        QQuickItem *restoredMetadata = restored.item(QStringLiteral("inspectorMetadataSection"));
        QVERIFY(restoredTags && restoredMetadata);
        QTRY_COMPARE(restoredTags->property("expanded").toBool(), false);
        QCOMPARE(restoredMetadata->property("expanded").toBool(), false);
    }

    void testInspectorSectionsStayCollapsedWithoutSessionState()
    {
        Pane p;
        QVERIFY(p.load(1));
        p.start();
        QQuickItem *metadata = p.item(QStringLiteral("inspectorMetadataSection"));
        QQuickItem *fileInfo = p.item(QStringLiteral("inspectorSection:File info"));
        QVERIFY(metadata);
        QVERIFY(fileInfo);
        QTRY_COMPARE(metadata->property("expanded").toBool(), false);
        QCOMPARE(fileInfo->property("expanded").toBool(), false);
    }

    // ── Main.qml wiring ────────────────────────────────────────────────────

private:
    // The page editor on its own.
    struct Page {
        ViewHarness h;
        KnowledgeStub stub;
        QQuickItem *root = nullptr;
        QString path;
        QString otherPath;
        QSignalSpy *closes = nullptr;

        ~Page() { delete closes; }
        bool load(const QString &name = QStringLiteral("report.pdf"))
        {
            h.files.createFiles({name, QStringLiteral("other.md")});
            path = h.files.path() + "/" + name;
            otherPath = h.files.path() + "/other.md";
            if (!h.load(QStringLiteral("src/qml/knowledge/PageEditor.qml"), "harnessModel"))
                return false;
            root = h.view.rootObject();
            if (!root)
                return false;
            closes = new QSignalSpy(root, SIGNAL(closeRequested()));
            return QTest::qWaitForWindowActive(&h.view);
        }
        bool start(bool readOnly = false, const QString &path_ = {})
        {
            if (!path_.isEmpty())
                path = path_;
            root->setProperty("readOnly", readOnly);
            if (readOnly)
                root->setProperty("readOnlyReason", QStringLiteral("knowledge isn't stored for remote locations"));
            root->setProperty("service", QVariant::fromValue(static_cast<QObject *>(&stub)));
            root->setProperty("path", path);
            if (!QTest::qWaitFor([&] { return root->property("loaded").toBool(); }, 2000))
                return false;
            root->forceActiveFocus();
            QMetaObject::invokeMethod(root, "focusEditor");
            return QTest::qWaitFor([&] { return editor() && editor()->hasActiveFocus(); }, 2000);
        }
        QQuickItem *item(const QString &name) { return ViewHarness::findItem(root, name); }
        QQuickItem *editor() { return item(QStringLiteral("pageTextEditor")); }
        QString text() { return root->property("text").toString(); }
        QString status()
        {
            QQuickItem *s = item(QStringLiteral("pageStatus"));
            return s ? s->property("text").toString() : QString();
        }
        bool shown(const QString &name)
        {
            QQuickItem *it = item(name);
            return it && it->isVisible();
        }
        void moveToEnd() { editor()->setProperty("cursorPosition", text().size()); }
        void type(const QString &s) { typeText(&h.view, s); }
    };

private slots:
    void testPageRoundTripsThroughTheStore()
    {
        Page p;
        QVERIFY(p.load());
        p.stub.pages[p.path] = {QStringLiteral("# Notes\n\nfirst"), 500};
        QVERIFY(p.start());
        QCOMPARE(p.text(), QStringLiteral("# Notes\n\nfirst"));
        QCOMPARE(p.root->property("baseVersion").toLongLong(), 500);
        QVERIFY(!p.shown("pageEmptyState"));

        p.moveToEnd();
        p.type(" line");
        QTRY_COMPARE_WITH_TIMEOUT(p.stub.callCount("savePage|"), 1, 3000);
        QCOMPARE(p.stub.calls.last(), "savePage|" + p.path + "|# Notes\n\nfirst line");
        QCOMPARE(p.stub.pages[p.path].first, QStringLiteral("# Notes\n\nfirst line"));
        QTRY_VERIFY(p.status().startsWith(QStringLiteral("Saved ")));
        QVERIFY(QRegularExpression(QStringLiteral(R"(^Saved \d\d:\d\d$)")).match(p.status()).hasMatch());
        // The editor adopts the version it wrote, so the next save isn't a conflict.
        QCOMPARE(p.root->property("baseVersion").toLongLong(), p.stub.pages[p.path].second);
        QVERIFY(!p.root->property("dirty").toBool());

        // The preview renders the same text as Markdown against the file's folder.
        QQuickItem *preview = p.item(QStringLiteral("pagePreviewText"));
        QVERIFY(preview);
        QCOMPARE(preview->property("baseUrl").toUrl().toLocalFile(), p.h.files.path() + "/");
    }

    void testAutosaveDebounceWritesOnce()
    {
        Page p;
        QVERIFY(p.load());
        QVERIFY(p.start());
        QVERIFY(p.shown("pageEmptyState"));
        QVERIFY(p.item("pageEmptyState")->property("text").toString().contains(QStringLiteral("report.pdf")));
        for (const QChar c : QStringLiteral("hello")) {
            QTest::keyClick(&p.h.view, c.toLatin1());
            QTest::qWait(100);
        }
        QVERIFY(!p.shown("pageEmptyState"));
        QTest::qWait(250);                         // < 500 ms since the last key
        QCOMPARE(p.stub.callCount("savePage|"), 0);
        QTRY_COMPARE_WITH_TIMEOUT(p.stub.callCount("savePage|"), 1, 2000);
        QTest::qWait(900);
        QCOMPARE(p.stub.callCount("savePage|"), 1);  // one write for the burst
        QCOMPARE(p.stub.pages[p.path].first, QStringLiteral("hello"));
    }

    void testPageAutosaveUsesConfiguredInterval()
    {
        Page p;
        QVERIFY(p.load());
        p.h.config->saveSettings({{"pageAutosaveMs", 1200}});
        QTRY_COMPARE(p.root->property("autosaveMs").toInt(), 1200);
        QVERIFY(p.start());
        p.moveToEnd();
        p.type("x");
        QTest::qWait(800);                         // past the old 500 ms default
        QCOMPARE(p.stub.callCount("savePage|"), 0);
        QTRY_COMPARE_WITH_TIMEOUT(p.stub.callCount("savePage|"), 1, 3000);
    }

    void testExternalChangeShowsTheConflictBanner()
    {
        Page p;
        QVERIFY(p.load());
        p.stub.pages[p.path] = {QStringLiteral("a\nb"), 500};
        QVERIFY(p.start());
        QVERIFY(!p.shown("pageConflictBanner"));

        p.stub.externalSave(p.path, QStringLiteral("a\ntheirs"));   // updated_ms moves on
        p.moveToEnd();
        p.type("c");
        QTRY_VERIFY_WITH_TIMEOUT(p.shown("pageConflictBanner"), 3000);
        QCOMPARE(p.stub.callCount("savePage|"), 0);                  // nothing silently written
        QCOMPARE(p.text(), QStringLiteral("a\nbc"));                  // nor merged
        QVERIFY(p.status().startsWith(QStringLiteral("[!]")));
        QTest::qWait(700);
        QCOMPARE(p.stub.callCount("savePage|"), 0);                  // autosave stays parked

        // Show diff: stored lines '-', mine '+'.
        QMetaObject::invokeMethod(p.item("pageShowDiff"), "clicked");
        QTRY_VERIFY(p.shown("pageDiff"));
        const QString diff = p.item("pageDiff")->property("text").toString();
        QVERIFY2(diff.contains(QStringLiteral("- theirs")) && diff.contains(QStringLiteral("+ bc"))
                 && diff.contains(QStringLiteral("  a")), qPrintable(diff));

        // Load theirs replaces the text and clears the banner, still without writing.
        QMetaObject::invokeMethod(p.item("pageLoadTheirs"), "clicked");
        QTRY_VERIFY(!p.shown("pageConflictBanner"));
        QCOMPARE(p.text(), QStringLiteral("a\ntheirs"));
        QCOMPARE(p.stub.callCount("savePage|"), 0);

        // Another clash; Keep mine writes this editor's text over theirs.
        p.stub.externalSave(p.path, QStringLiteral("third"));
        p.editor()->forceActiveFocus();
        p.moveToEnd();
        p.type("!");
        QTRY_VERIFY_WITH_TIMEOUT(p.shown("pageConflictBanner"), 3000);
        QMetaObject::invokeMethod(p.item("pageKeepMine"), "clicked");
        QTRY_COMPARE(p.stub.callCount("savePage|"), 1);
        QCOMPARE(p.stub.pages[p.path].first, QStringLiteral("a\ntheirs!"));
        QTRY_VERIFY(!p.shown("pageConflictBanner"));
        QTRY_VERIFY(p.status().startsWith(QStringLiteral("Saved ")));
    }

    void testListsIndentAndScopedFormattingKeys()
    {
        Page p;
        QVERIFY(p.load());
        QVERIFY(p.start());
        p.type("- a");
        QTest::keyClick(&p.h.view, Qt::Key_Return);
        QCOMPARE(p.text(), QStringLiteral("- a\n- "));
        QTest::keyClick(&p.h.view, Qt::Key_Return);                 // empty item ends the list
        QCOMPARE(p.text(), QStringLiteral("- a\n"));
        p.type("1. x");
        QTest::keyClick(&p.h.view, Qt::Key_Return);
        QCOMPARE(p.text(), QStringLiteral("- a\n1. x\n2. "));
        QTest::keyClick(&p.h.view, Qt::Key_Tab);
        QCOMPARE(p.text(), QStringLiteral("- a\n1. x\n  2. "));
        QTest::keyClick(&p.h.view, Qt::Key_Backtab, Qt::ShiftModifier);
        QCOMPARE(p.text(), QStringLiteral("- a\n1. x\n2. "));
        QVERIFY(p.editor()->hasActiveFocus());                       // Tab didn't move focus

        QTest::keyClick(&p.h.view, Qt::Key_B, Qt::ControlModifier);
        p.type("bold");
        QVERIFY(p.text().endsWith(QStringLiteral("2. **bold**")));
        QTest::keyClick(&p.h.view, Qt::Key_End);
        QTest::keyClick(&p.h.view, Qt::Key_I, Qt::ControlModifier);
        QVERIFY(p.text().endsWith(QStringLiteral("**bold****")));
        QTest::keyClick(&p.h.view, Qt::Key_K, Qt::ControlModifier);
        QVERIFY(p.text().contains(QStringLiteral("[link](url)")));

        // Ctrl+Shift+M cycles Edit -> Preview -> Split -> Edit.
        QCOMPARE(p.root->property("mode").toString(), QStringLiteral("edit"));
        QTest::keyClick(&p.h.view, Qt::Key_M, Qt::ControlModifier | Qt::ShiftModifier);
        QTRY_COMPARE(p.root->property("mode").toString(), QStringLiteral("preview"));
        QVERIFY(p.shown("pagePreview") && !p.editor()->isVisible());
        QTest::keyClick(&p.h.view, Qt::Key_M, Qt::ControlModifier | Qt::ShiftModifier);
        QTRY_COMPARE(p.root->property("mode").toString(), QStringLiteral("split"));
        QVERIFY(p.shown("pagePreview") && p.editor()->isVisible());
        QTest::keyClick(&p.h.view, Qt::Key_M, Qt::ControlModifier | Qt::ShiftModifier);
        QTRY_COMPARE(p.root->property("mode").toString(), QStringLiteral("edit"));
    }

    void testLinkCompletionInsertsAName()
    {
        Page p;
        QVERIFY(p.load());
        p.root->setProperty("linkCandidates", QStringList{"report.pdf", "budget.ods", "brief.md"});
        QVERIFY(p.start());
        p.type("see [[bu");
        QTRY_VERIFY(p.shown("pageLinkSuggestions"));
        QCOMPARE(p.root->property("linkMatches").toStringList(), QStringList{"budget.ods"});
        QTest::keyClick(&p.h.view, Qt::Key_Return);
        QCOMPARE(p.text(), QStringLiteral("see [[budget.ods]]"));
        QTRY_VERIFY(!p.shown("pageLinkSuggestions"));
        QVERIFY(p.item("pagePreviewText")->property("text").toString().contains(QStringLiteral("hyprfm-file:budget.ods")));
    }

    void testEscSavesThenAsksToClose()
    {
        Page p;
        QVERIFY(p.load());
        QVERIFY(p.start());
        QTest::keyClick(&p.h.view, Qt::Key_Escape);
        QTRY_COMPARE(p.closes->count(), 1);                          // clean: closes at once

        p.root->forceActiveFocus();
        QMetaObject::invokeMethod(p.root, "focusEditor");
        QTRY_VERIFY(p.editor()->hasActiveFocus());
        p.type("draft");
        p.stub.saveDelayMs = 300;                                    // keep the save in flight
        QTest::keyClick(&p.h.view, Qt::Key_Escape);                  // dirty: save first
        QCOMPARE(p.closes->count(), 1);
        QVERIFY(p.root->property("saving").toBool());
        QTRY_COMPARE(p.closes->count(), 2);
        QCOMPARE(p.stub.callCount("savePage|"), 1);
        QCOMPARE(p.stub.pages[p.path].first, QStringLiteral("draft"));
    }

    void testReadOnlyPageForRemotePaths()
    {
        Page p;
        QVERIFY(p.load());
        const QString remote = QStringLiteral("sftp://host/home/me/report.pdf");
        p.stub.pages[remote] = {QStringLiteral("stored"), 500};
        QVERIFY(p.start(true, remote));
        QVERIFY(p.shown("pageReadOnlyBanner"));
        QVERIFY(p.item("pageReadOnlyBanner")->property("message").toString().contains(QStringLiteral("remote")));
        QVERIFY(p.editor()->property("readOnly").toBool());
        QCOMPARE(p.stub.pageRequests, 0);                             // R23b: never looked up
        QCOMPARE(p.text(), QString());
        QVERIFY(p.shown("pageEmptyState"));
        p.type("xyz");
        QTest::keyClick(&p.h.view, Qt::Key_Return);
        QTest::qWait(800);
        QCOMPARE(p.text(), QString());
        QCOMPARE(p.stub.callCount("savePage|"), 0);
        QCOMPARE(p.stub.pages.value(remote).first, QStringLiteral("stored"));
        QTest::keyClick(&p.h.view, Qt::Key_Escape);
        QTRY_COMPARE(p.closes->count(), 1);
    }

    // R23a: two editors on one page (the dock editor and the Quick Preview Page
    // tab can be) both start from version N; the second save must come back as
    // a conflict, not overwrite the first.
    void testTwoEditorsRaceReportsAConflict()
    {
        Page p;
        QVERIFY(p.load());
        p.stub.pages[p.path] = {QStringLiteral("base"), 500};
        QVERIFY(p.start());
        QQmlComponent comp(p.h.view.engine(), QUrl::fromLocalFile(QStringLiteral(TEST_SOURCE_DIR "/src/qml/knowledge/PageEditor.qml")));
        QScopedPointer<QObject> obj(comp.create(p.h.view.rootContext()));
        QVERIFY2(obj, qPrintable(comp.errorString()));
        auto *second = qobject_cast<QQuickItem *>(obj.data());
        second->setParentItem(p.h.view.contentItem());
        second->setProperty("service", QVariant::fromValue(static_cast<QObject *>(&p.stub)));
        second->setProperty("path", p.path);
        QTRY_VERIFY(second->property("loaded").toBool());
        QCOMPARE(second->property("baseVersion").toLongLong(), 500);
        QQuickItem *secondEditor = ViewHarness::findItem(second, QStringLiteral("pageTextEditor"));
        QVERIFY(secondEditor && secondEditor != p.editor());

        // Both edit from version 500 and save in the same turn.
        p.editor()->setProperty("text", QStringLiteral("from the dock"));
        secondEditor->setProperty("text", QStringLiteral("from quick preview"));
        QVERIFY(QMetaObject::invokeMethod(p.root, "startSave"));
        QVERIFY(QMetaObject::invokeMethod(second, "startSave"));
        QTRY_COMPARE(p.stub.callCount("savePage|") + p.stub.callCount("conflict|"), 2);
        QCOMPARE(p.stub.callCount("savePage|"), 1);
        QCOMPARE(p.stub.callCount("conflict|"), 1);
        QCOMPARE(p.stub.pages[p.path].first, QStringLiteral("from the dock"));     // not overwritten
        QTRY_VERIFY(second->property("conflict").isValid() && !second->property("conflict").isNull()
                    && second->property("conflict").toMap().value("markdown") == QStringLiteral("from the dock"));
        QQuickItem *banner = ViewHarness::findItem(second, QStringLiteral("pageConflictBanner"));
        QTRY_VERIFY(banner && banner->isVisible());
        QTRY_VERIFY(p.status().startsWith(QStringLiteral("Saved ")));
        QVERIFY(!p.shown("pageConflictBanner"));
        second->setParentItem(nullptr);
    }

    // Switching files while a save is in flight: the old page's latest text is
    // still written (queued behind the in-flight save) and Esc still closes.
    void testSwitchFileWhileSavingKeepsTheOldEdit()
    {
        Page p;
        QVERIFY(p.load());
        p.stub.saveDelayMs = 400;
        QVERIFY(p.start());
        p.type("one");
        QTRY_COMPARE_WITH_TIMEOUT(p.stub.callCount("savePage|"), 1, 2000);   // in flight for 400 ms
        QVERIFY(p.root->property("saving").toBool());
        p.type(" two");
        p.root->setProperty("path", p.otherPath);                            // switch before it lands
        QTRY_COMPARE_WITH_TIMEOUT(p.stub.pages.value(p.path).first, QStringLiteral("one two"), 3000);
        QCOMPARE(p.stub.callCount("conflict|"), 0);
        QTRY_VERIFY(p.root->property("loaded").toBool());
        QCOMPARE(p.root->property("path").toString(), p.otherPath);
        QCOMPARE(p.text(), QString());

        // The new page saves and Esc waits for it, then closes.
        p.root->forceActiveFocus();
        QMetaObject::invokeMethod(p.root, "focusEditor");
        QTRY_VERIFY(p.editor()->hasActiveFocus());
        p.type("b");
        QTest::keyClick(&p.h.view, Qt::Key_Escape);
        QTRY_COMPARE_WITH_TIMEOUT(p.closes->count(), 1, 3000);
        QCOMPARE(p.stub.pages.value(p.otherPath).first, QStringLiteral("b"));
        QCOMPARE(p.stub.pages.value(p.path).first, QStringLiteral("one two"));
        QVERIFY(!p.root->property("saving").toBool());
    }

    void testUnavailableStoreMakesThePageReadOnly()
    {
        Page p;
        QVERIFY(p.load());
        p.stub.setReady(false, QStringLiteral("database is locked"));
        p.root->setProperty("service", QVariant::fromValue(static_cast<QObject *>(&p.stub)));
        p.root->setProperty("path", p.path);
        QTRY_VERIFY(p.shown("pageReadOnlyBanner"));
        QVERIFY(p.item("pageReadOnlyBanner")->property("message").toString().contains(QStringLiteral("database is locked")));
        QVERIFY(p.editor()->property("readOnly").toBool());
        QCOMPARE(p.stub.pageRequests, 0);
    }

private:
    struct App {
        QTemporaryDir home;
        QTemporaryDir moduleDir;
        QObject owner;
        KnowledgeStub knowledge;
        QueryStub query;
        SavedViewsStub views;
        UndoManagerProbe undoProbe;
        bool useUndoProbe = false;
        QString initialFilePath;
        TabListModel *tabs = nullptr;
        FileSystemModel *fileModel = nullptr;
        SessionState *session = nullptr;
        QQmlApplicationEngine engine;
        QQuickWindow *window = nullptr;

        bool load()
        {
            QDir().mkpath(moduleDir.path() + "/HyprFM");
            QFile src(QStringLiteral(TEST_MODULE_DIR "/HyprFM/qmldir"));
            QFile dst(moduleDir.path() + "/HyprFM/qmldir");
            if (!src.open(QIODevice::ReadOnly) || !dst.open(QIODevice::WriteOnly))
                return false;
            for (const QByteArray &line : src.readAll().split('\n'))
                if (!line.startsWith("prefer "))
                    dst.write(line + '\n');
            dst.close();
            QFile::link(QStringLiteral(TEST_MODULE_DIR "/HyprFM/qml"), moduleDir.path() + "/HyprFM/qml");

            if (QQuickStyle::name() != QStringLiteral("Basic")) QQuickStyle::setStyle("Basic");
            const QString configDir = home.path() + "/.config/hyprfm";
            QDir().mkpath(configDir);
            const QStringList themeDirs {QStringLiteral(TEST_SOURCE_DIR "/themes")};
            auto *config = new ConfigManager(configDir + "/config.toml", &owner, themeDirs);
            auto *theme = new ThemeLoader(&owner);
            theme->loadTheme(config->theme(), themeDirs);
            tabs = new TabListModel(&owner);
            if (!initialFilePath.isEmpty())
                tabs->activeTab()->navigateTo(initialFilePath);
            auto *bookmarks = new BookmarkModel(&owner);
            auto *fileOps = new FileOperations(&owner);
            auto *undoManager = new UndoManager(fileOps, &owner);
            auto *clipboard = new ClipboardManager(&owner);
            fileModel = new FileSystemModel(&owner);
            fileModel->setRootPath(initialFilePath.isEmpty()
                ? QStringLiteral(TEST_SOURCE_DIR "/src") : initialFilePath);
            auto *splitFsModel = new FileSystemModel(&owner);
            auto *millerParentModel = new FileSystemModel(&owner);
            auto *millerPreviewModel = new FileSystemModel(&owner);
            auto *searchResults = new SearchResultsModel(&owner);
            auto *searchProxy = new SearchProxyModel(&owner);
            searchProxy->setSourceModel(searchResults);
            auto *splitSearchResults = new SearchResultsModel(&owner);
            auto *splitSearchProxy = new SearchProxyModel(&owner);
            splitSearchProxy->setSourceModel(splitSearchResults);
            auto *searchService = new SearchService(&owner);
            searchService->setResultsModel(searchResults);
            auto *splitSearchService = new SearchService(&owner);
            splitSearchService->setResultsModel(splitSearchResults);
            auto *previewService = new PreviewService(&owner);
            auto *metadataExtractor = new MetadataExtractor(&owner);
            previewService->setMetadataExtractor(metadataExtractor);
            auto *iconProvider = new IconProvider(config->iconTheme());
            engine.addImageProvider("thumbnail", new ThumbnailProvider);
            engine.addImageProvider("icon", iconProvider);
            engine.addImageProvider("pdfpreview", new PdfPreviewProvider);
            auto *dragHelper = new DragHelper(iconProvider, &owner);

            engine.addImportPath(moduleDir.path());
            engine.addImportPath(QStringLiteral(TEST_SOURCE_DIR "/src/qml"));
            QQmlContext *ctx = engine.rootContext();
            ctx->setContextProperty("config", config);
            ctx->setContextProperty("theme", theme);
            ctx->setContextProperty("tabModel", tabs);
            ctx->setContextProperty("bookmarks", bookmarks);
            ctx->setContextProperty("fileOps", fileOps);
            ctx->setContextProperty("undoManager", useUndoProbe
                ? static_cast<QObject *>(&undoProbe) : static_cast<QObject *>(undoManager));
            ctx->setContextProperty("clipboard", clipboard);
            ctx->setContextProperty("dragHelper", dragHelper);
            ctx->setContextProperty("fsModel", fileModel);
            ctx->setContextProperty("splitFsModel", splitFsModel);
            ctx->setContextProperty("millerParentModel", millerParentModel);
            ctx->setContextProperty("millerPreviewModel", millerPreviewModel);
            ctx->setContextProperty("devices", new DeviceModel(&owner, true));
            ctx->setContextProperty("recentFiles", new RecentFilesModel(configDir + "/recents.json", &owner));
            ctx->setContextProperty("searchProxy", searchProxy);
            ctx->setContextProperty("searchResults", searchResults);
            ctx->setContextProperty("searchService", searchService);
            ctx->setContextProperty("splitSearchProxy", splitSearchProxy);
            ctx->setContextProperty("splitSearchResults", splitSearchResults);
            ctx->setContextProperty("splitSearchService", splitSearchService);
            ctx->setContextProperty("previewService", previewService);
            ctx->setContextProperty("metadataExtractor", metadataExtractor);
            ctx->setContextProperty("diskUsageService", new DiskUsageService(&owner));
            ctx->setContextProperty("remoteAccessService", new RemoteAccessService(&owner));
            ctx->setContextProperty("rcloneService", new RcloneService(&owner));
            ctx->setContextProperty("runtimeFeatures", new RuntimeFeaturesService(&owner));
            ctx->setContextProperty("dependencies", new DependencyChecker(&owner));
            session = new SessionState(&owner);
            ctx->setContextProperty("sessionState", session);
            ctx->setContextProperty("knowledge", &knowledge);
            ctx->setContextProperty("knowledgeQuery", &query);
            ctx->setContextProperty("savedViews", &views);
            engine.load(QUrl::fromLocalFile(QStringLiteral(TEST_SOURCE_DIR "/src/qml/Main.qml")));
            if (engine.rootObjects().isEmpty())
                return false;
            window = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
            if (!window)
                return false;
            window->resize(1100, 700);
            window->show();
            // Shortcuts only fire in the active window. On Wayland the
            // compositor activates it some time after the first expose.
            return QTest::qWaitForWindowExposed(window) && QTest::qWaitForWindowActive(window);
        }
        QQuickItem *item(const QString &name) { return ViewHarness::findItem(window->contentItem(), name); }
        int rowForPath(const QString &path) const
        {
            for (int row = 0; row < fileModel->rowCount(); ++row)
                if (fileModel->filePath(row) == path)
                    return row;
            return -1;
        }
        QQuickItem *activeSubView()
        {
            QVariant ret;
            QMetaObject::invokeMethod(window, "activeSubView", Q_RETURN_ARG(QVariant, ret));
            return qobject_cast<QQuickItem *>(ret.value<QObject *>());
        }
    };

private slots:
    void testCtrlIOpensDocksAndEscReturnsFocus()
    {
        App app;
        QVERIFY(app.load());
        QTest::qWait(200);
        QVERIFY(!app.item("knowledgeFilePane"));

        app.window->setProperty("inspectorWidth", 280);   // dock fits at any tiled size >= 760
        QTest::keyClick(app.window, Qt::Key_I, Qt::ControlModifier);
        QTRY_VERIFY(app.item("knowledgeFilePane"));
        QQuickItem *pane = app.item("knowledgeFilePane");
        QQuickItem *dock = app.item("inspectorDock");
        QVERIFY(dock);
        QTRY_VERIFY(dock->isVisible() && dock->width() > 0);
        QVERIFY(!app.window->property("inspectorOverlay").toBool());
        QTRY_VERIFY(inside(app.window->activeFocusItem(), pane));
        QTRY_COMPARE(app.window->activeFocusItem()->objectName(), QStringLiteral("tagInput"));
        QTRY_VERIFY(app.knowledge.knowledgeRequests > 0);

        QTest::keyClick(app.window, Qt::Key_Escape);
        QTRY_VERIFY(!inside(app.window->activeFocusItem(), pane));
        QQuickItem *view = app.activeSubView();
        QVERIFY(view);
        QTRY_VERIFY(view->hasActiveFocus());
        QVERIFY(app.window->property("inspectorOpen").toBool());     // the dock stays

        // Ctrl+Shift+I flips to the overlay sheet; the dock gives its width back.
        QTest::keyClick(app.window, Qt::Key_I, Qt::ControlModifier | Qt::ShiftModifier);
        QTRY_VERIFY(app.window->property("inspectorOverlay").toBool());
        QTRY_VERIFY(!dock->isVisible());       // the layout skips it, so the view widens
        QTest::keyClick(app.window, Qt::Key_I, Qt::ControlModifier | Qt::ShiftModifier);
        QTRY_VERIFY(!app.window->property("inspectorOverlay").toBool());

        QTest::keyClick(app.window, Qt::Key_I, Qt::ControlModifier);
        QTRY_VERIFY(!app.window->property("inspectorOpen").toBool());
        QTRY_VERIFY(!dock->isVisible());
    }

    // Automatic layout floats the inspector when docking would leave the file
    // view under inspectorMinViewWidth. The window can't be made narrow to get
    // there (minimumWidth 760, and a tiling compositor picks the size), so the
    // test widens the dock instead, which is the same reachable state.
    void testInspectorWidthPersistsWhenDragEnds()
    {
        App app;
        QVERIFY(app.load());
        QTest::qWait(200);
        QTest::keyClick(app.window, Qt::Key_I, Qt::ControlModifier);
        QTRY_VERIFY(app.item("knowledgeFilePane"));
        QQuickItem *pane = app.item("knowledgeFilePane");
        QVERIFY(pane);
        QQuickItem *handle = app.item("inspectorResizeHandle");
        QVERIFY(handle);
        const int before = app.window->property("inspectorWidth").toInt();
        // The handle emits widthDragged while moving and widthDragFinished on
        // release; Main writes session state only on the latter.
        QVERIFY(QMetaObject::invokeMethod(pane, "widthDragged", Q_ARG(qreal, -70.0)));
        QVERIFY(QMetaObject::invokeMethod(pane, "widthDragFinished"));
        const int after = app.window->property("inspectorWidth").toInt();
        QVERIFY(after > before);
        QCOMPARE(app.session->inspectorWidth(), after);
    }

    void testSessionFileRoundTripsInspectorState()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        SessionState saved;
        saved.setInspectorWidth(357);
        saved.setInspectorSections(QStringLiteral("{\"Tags\":false,\"Metadata\":true}"));

        QJsonObject session;
        saved.saveInspectorState(&session);
        QFile file(dir.filePath(QStringLiteral("session.json")));
        QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
        file.write(QJsonDocument(session).toJson(QJsonDocument::Compact));
        file.close();

        QVERIFY(file.open(QIODevice::ReadOnly));
        const QJsonObject readBack = QJsonDocument::fromJson(file.readAll()).object();
        file.close();
        SessionState restored;
        restored.restoreInspectorState(readBack);
        QCOMPARE(restored.inspectorWidth(), 357);
        QCOMPARE(restored.inspectorSections(), saved.inspectorSections());

        // An old file without the keys keeps the "nothing saved" defaults.
        SessionState oldFile;
        oldFile.restoreInspectorState(QJsonObject{{QStringLiteral("gridColumns"), 6}});
        QCOMPARE(oldFile.inspectorWidth(), 0);
        QCOMPARE(oldFile.inspectorSections(), QString());
    }

    void testSettingsKnowledgeDropdownsUseServiceDefinitions()
    {
        App app;
        app.knowledge.definitions = {textDef("priority", "Priority", "enum", statusOptions()),
                                     textDef("due", "Due", "date")};
        QVERIFY(app.load());
        QTest::qWait(200);
        QVERIFY(QMetaObject::invokeMethod(app.window, "openSettingsPanel"));
        QObject *panel = app.window->findChild<QObject *>(QStringLiteral("settingsPanel"));
        QVERIFY(panel);
        QVERIFY(QMetaObject::invokeMethod(panel, "showSection", Q_ARG(QVariant, 3)));

        QTRY_COMPARE(panel->property("boardGroupLabels").toList().size(), 2);
        QCOMPARE(panel->property("boardGroupLabels").toList().at(1).toString(),
                 QStringLiteral("Priority"));
        QTRY_COMPARE(panel->property("calendarDateLabels").toList().size(), 2);
        QCOMPARE(panel->property("calendarDateLabels").toList().at(1).toString(),
                 QStringLiteral("Due"));
        QCOMPARE(panel->property("boardGroupValues").toList().at(1).toString(),
                 QStringLiteral("priority"));
        QCOMPARE(panel->property("calendarDateValues").toList().at(1).toString(),
                 QStringLiteral("due"));
        QVERIFY(!panel->property("knowledgeDefinitionsFailed").toBool());
    }

    void testConfiguredInspectorLayoutAppliesWithoutAPin()
    {
        App app;
        QVERIFY(app.load());
        auto *config = qobject_cast<ConfigManager *>(
            app.engine.rootContext()->contextProperty("config").value<QObject *>());
        QVERIFY(config);
        config->saveSettings({{"inspectorDefaultLayout", "overlay"}});
        QTRY_VERIFY(app.window->property("inspectorOverlay").toBool());
        config->saveSettings({{"inspectorDefaultLayout", "dock"}});
        QTRY_VERIFY(!app.window->property("inspectorOverlay").toBool());

        // Ctrl+Shift+I still pins the opposite layout for the session.
        app.window->setProperty("inspectorLayoutOverride", QString());
        QTest::keyClick(app.window, Qt::Key_I, Qt::ControlModifier | Qt::ShiftModifier);
        QTRY_VERIFY(app.window->property("inspectorOverlay").toBool());
        QCOMPARE(app.window->property("inspectorLayoutOverride").toString(), QStringLiteral("overlay"));
    }

    void testNarrowViewUsesTheOverlayAndCtrlShiftIToggles()
    {
        App app;
        QVERIFY(app.load());
        QTRY_VERIFY(app.window->width() >= app.window->minimumWidth());
        app.window->setProperty("inspectorWidth", app.window->width());
        QTRY_VERIFY(app.window->property("inspectorNarrow").toBool());

        // Ctrl+I works with no control focused.
        app.window->contentItem()->forceActiveFocus();
        QTest::keyClick(app.window, Qt::Key_I, Qt::ControlModifier);
        QTRY_VERIFY(app.item("knowledgeFilePane"));
        QQuickItem *pane = app.item("knowledgeFilePane");
        QVERIFY(app.window->property("inspectorOverlay").toBool());
        QVERIFY(!app.item("inspectorDock")->isVisible());
        QTRY_VERIFY(inside(app.window->activeFocusItem(), pane));

        // Ctrl+Shift+I pins the dock even when narrow, and back to the overlay.
        QTest::keyClick(app.window, Qt::Key_I, Qt::ControlModifier | Qt::ShiftModifier);
        QTRY_VERIFY(!app.window->property("inspectorOverlay").toBool());
        QTRY_VERIFY(app.item("inspectorDock")->isVisible());
        QTest::keyClick(app.window, Qt::Key_I, Qt::ControlModifier | Qt::ShiftModifier);
        QTRY_VERIFY(app.window->property("inspectorOverlay").toBool());
        QTRY_VERIFY(!app.item("inspectorDock")->isVisible());

        // Esc on the overlay closes it and returns focus to the file view.
        pane->forceActiveFocus();
        QMetaObject::invokeMethod(pane, "focusFirst");
        QTRY_VERIFY(inside(app.window->activeFocusItem(), pane));
        QTest::keyClick(app.window, Qt::Key_Escape);
        QTRY_VERIFY(!app.window->property("inspectorOpen").toBool());
        QQuickItem *view = app.activeSubView();
        QVERIFY(view);
        QTRY_VERIFY(view->hasActiveFocus());
    }

    void testReadOnlyContextsAreGated()
    {
        App app;
        QVERIFY(app.load());
        auto reason = [&](const QVariantList &paths) {
            QVariant ret;
            QMetaObject::invokeMethod(app.window, "inspectorReadOnlyReasonFor",
                                      Q_RETURN_ARG(QVariant, ret), Q_ARG(QVariant, paths));
            return ret.toString();
        };
        QVERIFY(reason({QStringLiteral("trash:///old.txt")}).contains(QStringLiteral("trash")));
        QVERIFY(reason({QStringLiteral("sftp://host/home/me/a.txt")}).contains(QStringLiteral("remote")));
        QCOMPARE(reason({QStringLiteral(TEST_SOURCE_DIR "/README.md")}), QString());
    }

    void testCtrlShiftPOpensThePageAndEscReturnsFocus()
    {
        App app;
        QVERIFY(app.load());
        QTest::qWait(200);
        QVERIFY(!app.item("pageEditor"));
        QQuickItem *view = app.activeSubView();
        QVERIFY(view);
        view->forceActiveFocus();

        QTest::keyClick(app.window, Qt::Key_P, Qt::ControlModifier | Qt::ShiftModifier);
        QTRY_VERIFY(app.item("pageEditor"));
        QQuickItem *page = app.item("pageEditor");
        QTRY_VERIFY(page->isVisible());
        QVERIFY(app.window->property("pageEditorOpen").toBool());
        QVERIFY(!app.window->property("pageEditorPath").toString().isEmpty());
        QCOMPARE(page->property("path").toString(), app.window->property("pageEditorPath").toString());
        QTRY_VERIFY(inside(app.window->activeFocusItem(), page));
        QCOMPARE(app.window->activeFocusItem()->objectName(), QStringLiteral("pageTextEditor"));
        // Docked at half the window when there's room, else a full overlay.
        const bool overlay = app.window->property("pageEditorOverlay").toBool();
        QCOMPARE(app.item("pageEditorDock")->isVisible(), !overlay);
        if (overlay)
            QCOMPARE(page->width(), app.window->contentItem()->width());
        else
            QCOMPARE(qRound(page->width()), qRound(app.window->width() * 0.5));

        // Ctrl+B is the editor's while it has focus (Main binds Ctrl+Shift+B, not Ctrl+B,
        // but the editor must win either way).
        QTest::keyClick(app.window, Qt::Key_B, Qt::ControlModifier);
        QTRY_COMPARE(page->property("text").toString(), QStringLiteral("****"));

        QTest::keyClick(app.window, Qt::Key_Escape);
        QTRY_VERIFY(!app.window->property("pageEditorOpen").toBool());
        QTRY_VERIFY(!page->isVisible());
        QTRY_VERIFY(app.activeSubView()->hasActiveFocus());
        QTRY_COMPARE(app.knowledge.callCount("savePage|"), 1);       // Esc flushed the edit
    }

    void testInspectorOpenPageAndDockHandOff()
    {
        App app;
        QVERIFY(app.load());
        app.window->setProperty("inspectorWidth", 280);
        QTest::keyClick(app.window, Qt::Key_I, Qt::ControlModifier);
        QTRY_VERIFY(app.item("knowledgeFilePane"));
        QQuickItem *pane = app.item("knowledgeFilePane");
        const QString target = QStringLiteral(TEST_SOURCE_DIR "/README.md");
        QVERIFY(QMetaObject::invokeMethod(pane, "openPageRequested", Q_ARG(QString, target)));
        QTRY_VERIFY(app.item("pageEditor"));
        QCOMPARE(app.window->property("pageEditorPath").toString(), target);
        QCOMPARE(app.window->property("pageEditorReadOnlyReason").toString(), QString());
        // When docked, the page takes the inspector dock's place.
        if (!app.window->property("pageEditorOverlay").toBool())
            QTRY_VERIFY(!app.item("inspectorDock")->isVisible());
        QTRY_VERIFY(inside(app.window->activeFocusItem(), app.item("pageEditor")));
        QTest::keyClick(app.window, Qt::Key_Escape);
        QTRY_VERIFY(!app.window->property("pageEditorOpen").toBool());
        QVERIFY(app.window->property("inspectorOpen").toBool());
        QTRY_VERIFY(app.item("inspectorDock")->isVisible());          // and gets it back
    }

    void testRemotePageOpensReadOnly()
    {
        App app;
        QVERIFY(app.load());
        QVERIFY(QMetaObject::invokeMethod(app.window, "openPageEditor",
                                          Q_ARG(QVariant, QStringLiteral("sftp://host/home/me/a.txt"))));
        QTRY_VERIFY(app.item("pageEditor"));
        QVERIFY(app.window->property("pageEditorReadOnlyReason").toString().contains(QStringLiteral("remote")));
        QQuickItem *editor = app.item("pageTextEditor");
        QVERIFY(editor && editor->property("readOnly").toBool());
        QTRY_VERIFY(app.item("pageReadOnlyBanner")->isVisible());
    }

    void testQuickPreviewPageTabAndKeys()
    {
        App app;
        QVERIFY(app.load());
        QFile file(app.home.path() + "/note.txt");
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("hello\n");
        file.close();
        QVERIFY(QMetaObject::invokeMethod(app.window, "showQuickPreview", Q_ARG(QVariant, file.fileName())));
        QQuickItem *preview = app.item("quickPreview");
        QVERIFY(preview);
        QTRY_VERIFY(preview->hasActiveFocus());

        QTest::keyClick(app.window, Qt::Key_3);
        QTRY_VERIFY(app.knowledge.calls.contains("setRating|" + file.fileName() + "|3"));

        QTest::keyClick(app.window, Qt::Key_P);
        QTRY_COMPARE(preview->property("tab").toString(), QStringLiteral("page"));
        QQuickItem *pageLoader = app.item("quickPreviewPage");
        QVERIFY(pageLoader);
        QTRY_VERIFY(ViewHarness::findItem(pageLoader, "pageEditor"));
        QQuickItem *page = ViewHarness::findItem(pageLoader, "pageEditor");
        QCOMPARE(page->property("path").toString(), file.fileName());
        QTRY_VERIFY(inside(app.window->activeFocusItem(), page));
        typeText(app.window, QStringLiteral("p3"));                  // typed into the page, not keys
        QCOMPARE(page->property("text").toString(), QStringLiteral("p3"));
        QCOMPARE(app.knowledge.callCount("setRating|"), 1);
        QTest::keyClick(app.window, Qt::Key_Escape);                 // back to the preview tab
        QTRY_COMPARE(preview->property("tab").toString(), QStringLiteral("preview"));
        QVERIFY(preview->property("active").toBool());
        QTRY_COMPARE(app.knowledge.callCount("savePage|"), 1);

        // I hands the file to the inspector and closes the preview.
        QTRY_VERIFY(preview->hasActiveFocus());
        QTest::keyClick(app.window, Qt::Key_I);
        QTRY_VERIFY(!preview->property("active").toBool());
        QTRY_VERIFY(app.window->property("inspectorOpen").toBool());
    }

    // T opens a tag popover over the preview (UX §2.8), not the inspector.
    void testQuickPreviewTEditsTagsInAPopover()
    {
        App app;
        QVERIFY(app.load());
        QFile file(app.home.path() + "/tagme.txt");
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("hello\n");
        file.close();
        app.knowledge.addTagTo(file.fileName(), "draft", 1);
        QVERIFY(QMetaObject::invokeMethod(app.window, "showQuickPreview", Q_ARG(QVariant, file.fileName())));
        QQuickItem *preview = app.item("quickPreview");
        QVERIFY(preview);
        QTRY_VERIFY(preview->hasActiveFocus());

        QTest::keyClick(app.window, Qt::Key_T);
        QQuickItem *popover = app.item("quickPreviewTagPopover");
        QVERIFY(popover);
        QTRY_VERIFY(popover->isVisible());
        QTRY_VERIFY(inside(app.window->activeFocusItem(), popover));
        QVERIFY(preview->property("active").toBool());
        QVERIFY(!app.window->property("inspectorOpen").toBool());
        QTRY_COMPARE(preview->property("popoverTags").toList().size(), 1);   // the stored tag

        typeText(app.window, QStringLiteral("urgent"));                  // letters are text, not keys
        QCOMPARE(app.knowledge.callCount("setRating|"), 0);
        QTest::keyClick(app.window, Qt::Key_Return);
        QTRY_VERIFY(app.knowledge.calls.contains("addTag|" + file.fileName() + "|urgent"));
        QTRY_COMPARE(preview->property("popoverTags").toList().size(), 2);
        QTRY_COMPARE(preview->property("knowledgeStatus").toString(), QStringLiteral("Tagged urgent"));

        // Left with an empty field must not browse to another file behind it.
        const QString before = preview->property("filePath").toString();
        QTest::keyClick(app.window, Qt::Key_Left);
        QCOMPARE(preview->property("filePath").toString(), before);

        // Left walked onto the last chip; Esc goes back to the field first,
        // then a second Esc leaves the popover only and focus returns.
        QTest::keyClick(app.window, Qt::Key_Escape);
        QVERIFY(popover->isVisible());
        QTest::keyClick(app.window, Qt::Key_Escape);
        QTRY_VERIFY(!popover->isVisible());
        QVERIFY(preview->property("active").toBool());
        QTRY_VERIFY(preview->hasActiveFocus());
        QVERIFY(!app.window->property("inspectorOpen").toBool());
    }

    void testQuickPreviewTIsGatedForRemotePaths()
    {
        App app;
        QVERIFY(app.load());
        QVERIFY(QMetaObject::invokeMethod(app.window, "showQuickPreview",
                                          Q_ARG(QVariant, QStringLiteral("sftp://host/remote.txt"))));
        QQuickItem *preview = app.item("quickPreview");
        QVERIFY(preview);
        QTRY_VERIFY(preview->hasActiveFocus());
        QTest::keyClick(app.window, Qt::Key_T);
        QTRY_VERIFY(preview->property("knowledgeStatus").toString().startsWith("[!] Read-only"));
        QVERIFY(!app.item("quickPreviewTagPopover")->isVisible());
        QCOMPARE(app.knowledge.knowledgeRequests, 0);
    }

    void testShortcutsDialogListsTheKnowledgeGroup()
    {
        App app;
        QVERIFY(app.load());
        QVERIFY(QMetaObject::invokeMethod(app.window, "openKeyboardShortcutsDialog"));
        QTRY_VERIFY(app.item("keyboardShortcutsDialog"));
        QObject *dialog = app.item("keyboardShortcutsDialog");
        const QVariantList entries = dialog->property("shortcutEntries").toList();

        QHash<QString, QVariantMap> byAction, byLabel;
        for (const QVariant &v : entries) {
            const QVariantMap e = v.toMap();
            byLabel.insert(e.value("label").toString(), e);
            if (!e.value("fixed").toBool())
                byAction.insert(e.value("action").toString(), e);
        }
        for (const char *action : {"toggle_inspector", "inspector_dock", "page_editor", "save_view",
                                   "knowledge_board", "knowledge_calendar", "knowledge_gallery"}) {
            QVERIFY2(byAction.contains(action), action);
            QCOMPARE(byAction.value(action).value("group").toString(), QStringLiteral("Knowledge"));
        }
        QCOMPARE(byAction.value("knowledge_board").value("sequence").toString(), QStringLiteral("Ctrl+4"));
        QVERIFY(byLabel.value("Quick Preview: Edit Tags").value("fixed").toBool());
        QCOMPARE(byLabel.value("Quick Preview: Edit Tags").value("group").toString(), QStringLiteral("Knowledge"));
        QVERIFY(byLabel.value("Add Property").value("sequence").toString().isEmpty());
        QCOMPARE(byLabel.value(QString::fromUtf8("Go to Tab 1–8 / Last Tab")).value("group").toString(),
                 QStringLiteral("Tabs"));
        QVERIFY(dialog->property("conflictLabels").toMap().isEmpty());

        // Fixed rows never enter the drafts that saveShortcuts() writes.
        const QVariantMap drafts = dialog->property("draftShortcuts").toMap();
        QVERIFY(drafts.contains("save_view"));
        QVERIFY(!drafts.contains(QString()));
        QCOMPARE(drafts.size(), byAction.size());
    }

    // A hand-edited duplicate Qt treats as the same key: "Shift+Ctrl+Z" and
    // the default "Ctrl+Shift+Z" are both Ctrl+Shift+Z, so Undo and Redo both
    // die. The row has to render the warning, not just compute it.
    void testShortcutsDialogFlagsEquivalentDuplicates()
    {
        App app;
        QDir().mkpath(app.home.path() + "/.config/hyprfm");
        QFile cfg(app.home.path() + "/.config/hyprfm/config.toml");
        QVERIFY(cfg.open(QIODevice::WriteOnly));
        cfg.write("[shortcuts]\nundo = \"Shift+Ctrl+Z\"\n");
        cfg.close();

        QVERIFY(app.load());
        QVERIFY(QMetaObject::invokeMethod(app.window, "openKeyboardShortcutsDialog"));
        QTRY_VERIFY(app.item("keyboardShortcutsDialog"));
        QObject *dialog = app.item("keyboardShortcutsDialog");

        QTRY_VERIFY(dialog->property("conflictLabels").toMap().contains("undo"));
        const QVariantMap labels = dialog->property("conflictLabels").toMap();
        QCOMPARE(labels.value("undo").toString(), QStringLiteral("Redo"));
        QCOMPARE(labels.value("redo").toString(), QStringLiteral("Undo"));
        QTRY_VERIFY(renderedTextContains(app.window->contentItem(),
                                         QStringLiteral("[!] Also bound to Redo")));
    }

    // Quick Preview's item-level keys claim the key first, so a global action
    // recorded as T cannot swallow the tag popover.
    void testQuickPreviewKeysBeatAConflictingGlobalShortcut()
    {
        App app;
        QVERIFY(app.load());
        auto *config = qobject_cast<ConfigManager *>(
            app.engine.rootContext()->contextProperty("config").value<QObject *>());
        QVERIFY(config);
        config->saveShortcuts({{"new_file", "T"}});
        QTRY_COMPARE(config->shortcut("new_file"), QStringLiteral("T"));
        QTest::qWait(200);   // let the QML Shortcut rebind from shortcutMap

        QFile file(app.home.path() + "/keys.txt");
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("hello\n");
        file.close();
        QVERIFY(QMetaObject::invokeMethod(app.window, "showQuickPreview", Q_ARG(QVariant, file.fileName())));
        QQuickItem *preview = app.item("quickPreview");
        QVERIFY(preview);
        QTRY_VERIFY(preview->hasActiveFocus());

        QTest::keyClick(app.window, Qt::Key_T);
        QTRY_VERIFY(app.item("quickPreviewTagPopover"));
        QTRY_VERIFY(app.item("quickPreviewTagPopover")->isVisible());
        QVERIFY(!app.item("newFileDialog"));   // the global New File stayed closed
    }

    void testReducedMotionDropsInspectorTravel()
    {
        App app;
        QVERIFY(app.load());
        auto *config = qobject_cast<ConfigManager *>(
            app.engine.rootContext()->contextProperty("config").value<QObject *>());
        QVERIFY(config);
        QQmlExpression reduced(qmlContext(app.window), app.window, QStringLiteral("Theme.reducedMotion"));
        QQmlExpression capped(qmlContext(app.window), app.window, QStringLiteral("Theme.motionMs(300)"));
        QCOMPARE(reduced.evaluate().toBool(), false);
        QCOMPARE(capped.evaluate().toInt(), 300);

        auto closedOffset = [&]() -> qreal {
            app.window->setProperty("inspectorWidth", 280);
            QTest::keyClick(app.window, Qt::Key_I, Qt::ControlModifier);
            [&] { QTRY_VERIFY(app.item("knowledgeFilePane")); }();
            QQuickItem *pane = app.item("knowledgeFilePane");
            [&] { QTRY_COMPARE(pane->opacity(), 1.0); }();
            QTest::keyClick(app.window, Qt::Key_I, Qt::ControlModifier);
            [&] { QTRY_COMPARE(pane->opacity(), 0.0); }();
            QQmlListReference transforms(pane, "transform");
            return transforms.count() ? transforms.at(0)->property("x").toReal() : -1;
        };
        QVERIFY(qAbs(closedOffset()) == 24);                   // normal: slides out

        config->saveSettings({{"reduceMotion", true}});
        QTRY_COMPARE(reduced.evaluate().toBool(), true);
        QCOMPARE(capped.evaluate().toInt(), 150);
        QCOMPARE(closedOffset(), 0.0);                        // reduced: fade only
    }
    // ── Task 8: board, calendar, gallery ──────────────────────────────────
private:
    struct KView {
        ViewHarness h;
        KnowledgeStub stub;
        QueryStub query;
        QQuickItem *root = nullptr;
        bool load(const QString &qml)
        {
            if (!h.load(qml, "harnessModel"))
                return false;
            root = h.view.rootObject();
            root->setProperty("service", QVariant::fromValue(static_cast<QObject *>(&stub)));
            root->setProperty("queryModel", QVariant::fromValue(static_cast<QObject *>(&query)));
            return true;
        }
        QString status(const char *name) const
        {
            QQuickItem *s = ViewHarness::findItem(root, QString::fromLatin1(name));
            return s ? s->property("text").toString() : QString();
        }
    };
    static QVariantList statusOptions()
    {
        return {QVariantMap{{"value", "todo"}, {"label", "Todo"}, {"slot", 0}},
                QVariantMap{{"value", "doing"}, {"label", "Doing"}, {"slot", 1}},
                QVariantMap{{"value", "done"}, {"label", "Done"}, {"slot", 2}}};
    }
    static QVariantMap fileRow(const QString &path, const QVariantMap &values = {},
                               const QString &mime = "text/plain", bool isDir = false)
    {
        return {{"path", path}, {"values", values}, {"mime", mime}, {"rating", 0},
                {"tags", QVariantList()}, {"is_dir", isDir}};
    }

private slots:

    void testBoardGroupsByStatusWithNoStatusFirst()
    {
        KView v;
        v.stub.definitions = {textDef("priority", "Priority", "enum", statusOptions()),
                              textDef("status", "Status", "enum", statusOptions())};
        v.query.setRows({fileRow("/w/a.txt", {{"status", "todo"}}), fileRow("/w/b.txt"),
                         fileRow("/w/c.txt", {{"status", "done"}}), fileRow("/w/d.txt", {{"status", "todo"}})});
        QVERIFY(v.load("src/qml/knowledge/KnowledgeBoardView.qml"));
        QTRY_COMPARE(v.root->property("columns").toList().size(), 4);
        const QVariantList cols = v.root->property("columns").toList();
        QCOMPARE(v.root->property("groupKey").toString(), QStringLiteral("status"));   // status wins over the first enum
        QCOMPARE(cols[0].toMap().value("label").toString(), QStringLiteral("No status"));
        QCOMPARE(cols[0].toMap().value("cards").toList().size(), 1);
        QCOMPARE(cols[1].toMap().value("label").toString(), QStringLiteral("Todo"));
        QCOMPARE(cols[1].toMap().value("cards").toList().size(), 2);
        QCOMPARE(cols[3].toMap().value("cards").toList().size(), 1);

        // Fixed card height and a hairline border on every card (R9).
        const int h = v.root->property("cardHeight").toInt();
        for (const QString p : {"/w/a.txt", "/w/b.txt", "/w/c.txt", "/w/d.txt"}) {
            QQuickItem *card = nullptr;
            QTRY_VERIFY((card = v.h.item("boardCard:" + p)));
            QCOMPARE(int(card->height()), h);
            QVERIFY(card->property("border").value<QObject *>()->property("width").toInt() >= 1);
            QVERIFY(accessibleName(card).startsWith(QFileInfo(p).fileName()));
        }
        QCOMPARE(accessibleName(v.h.item("boardColumn1")), QStringLiteral("Todo, 2 files"));
    }

    void testBoardHonoursConfiguredGroupProperty()
    {
        KView v;
        v.stub.definitions = {textDef("priority", "Priority", "enum", statusOptions()),
                              textDef("status", "Status", "enum", statusOptions())};
        v.query.setRows({fileRow("/w/a.txt", {{"priority", "todo"}}),
                         fileRow("/w/b.txt", {{"priority", "done"}})});
        QVERIFY(v.load("src/qml/knowledge/KnowledgeBoardView.qml"));
        v.root->setProperty("groupByProperty", QStringLiteral("priority"));
        QTRY_COMPARE(v.root->property("groupKey").toString(), QStringLiteral("priority"));
        QCOMPARE(v.root->property("columns").toList().size(), 4);   // No priority + 3 options

        // A key that no longer exists falls back to the automatic choice.
        v.root->setProperty("groupByProperty", QStringLiteral("missing"));
        QTRY_COMPARE(v.root->property("groupKey").toString(), QStringLiteral("status"));
    }

    void testCalendarHonoursConfiguredDateProperty()
    {
        KView v;
        v.stub.definitions = {textDef("start", "Start", "date"), textDef("due", "Due", "date")};
        v.query.setRows({fileRow("/w/a.txt", {{"start", "2026-01-02"}, {"due", "2026-03-04"}})});
        QVERIFY(v.load("src/qml/knowledge/KnowledgeCalendarView.qml"));
        QTRY_COMPARE(v.root->property("dateDef").toMap().value("key").toString(),
                     QStringLiteral("start"));
        v.root->setProperty("defaultDateProperty", QStringLiteral("due"));
        QTRY_COMPARE(v.root->property("dateDef").toMap().value("key").toString(),
                     QStringLiteral("due"));
        QCOMPARE(v.root->property("sourceKey").toString(), QString());

        // A stale preference falls back to the first date property.
        v.root->setProperty("defaultDateProperty", QStringLiteral("missing"));
        QTRY_COMPARE(v.root->property("dateDef").toMap().value("key").toString(),
                     QStringLiteral("start"));
    }

    void testBoardKeysMoveFocusAndCards()
    {
        KView v;
        v.stub.definitions = {textDef("status", "Status", "enum", statusOptions())};
        v.query.setRows({fileRow("/w/a.txt", {{"status", "todo"}}), fileRow("/w/b.txt", {{"status", "todo"}}),
                         fileRow("/w/c.txt", {{"status", "done"}})});
        QVERIFY(v.load("src/qml/knowledge/KnowledgeBoardView.qml"));
        QTRY_COMPARE(v.root->property("columns").toList().size(), 4);
        v.root->forceActiveFocus();
        v.root->setProperty("focusedPath", "/w/a.txt");

        QTest::keyClick(&v.h.view, Qt::Key_Down);                          // within the column
        QCOMPARE(v.root->property("focusedPath").toString(), QStringLiteral("/w/b.txt"));
        QTest::keyClick(&v.h.view, Qt::Key_Right);                         // the empty Doing column takes focus
        QTest::keyClick(&v.h.view, Qt::Key_Right);
        QCOMPARE(v.root->property("focusedPath").toString(), QStringLiteral("/w/c.txt"));
        QTest::keyClick(&v.h.view, Qt::Key_Left);
        QTest::keyClick(&v.h.view, Qt::Key_Left);
        QCOMPARE(v.root->property("focusedPath").toString(), QStringLiteral("/w/a.txt"));

        // Alt+Shift+Right moves the focused card one column: one write, one report.
        QTest::keyClick(&v.h.view, Qt::Key_Right, Qt::AltModifier | Qt::ShiftModifier);
        QCOMPARE(v.stub.callCount("setValue|"), 1);
        QVERIFY(v.stub.calls.contains("setValue|/w/a.txt|status|doing"));
        QCOMPARE(v.root->property("focusedPath").toString(), QStringLiteral("/w/a.txt"));   // focus follows
        QCOMPARE(v.root->property("focusedSpot").toMap().value("col").toInt(), 2);
        QTRY_COMPARE(v.status("boardStatus"), QStringLiteral("Status Doing applied to 1 file"));
        v.query.applyValue("/w/a.txt", "status", "doing");
        QTRY_VERIFY(v.root->property("pending").toMap().isEmpty());
        QCOMPARE(v.root->property("focusedSpot").toMap().value("col").toInt(), 2);

        // Alt+Shift+Left twice: back to Todo, then to No status (a clear).
        QTest::keyClick(&v.h.view, Qt::Key_Left, Qt::AltModifier | Qt::ShiftModifier);
        QTest::keyClick(&v.h.view, Qt::Key_Left, Qt::AltModifier | Qt::ShiftModifier);
        QVERIFY(v.stub.calls.contains("setValue|/w/a.txt|status|<clear>"));
        QCOMPARE(v.root->property("focusedSpot").toMap().value("col").toInt(), 0);

        // Space previews in board order.
        QSignalSpy preview(v.root, SIGNAL(previewRequested(QString,QVariant)));
        QTest::keyClick(&v.h.view, Qt::Key_Space);
        QCOMPARE(preview.count(), 1);
        QCOMPARE(preview.at(0).at(0).toString(), QStringLiteral("/w/a.txt"));
    }

    void testBoardDragWritesOneValuePerCardAndReportsOnce()
    {
        KView v;
        v.stub.definitions = {textDef("status", "Status", "enum", statusOptions())};
        v.query.setRows({fileRow("/w/a.txt", {{"status", "todo"}}), fileRow("/w/b.txt", {{"status", "todo"}}),
                         fileRow("/w/c.txt")});
        QVERIFY(v.load("src/qml/knowledge/KnowledgeBoardView.qml"));
        QTRY_VERIFY(v.h.item("boardCard:/w/a.txt"));
        QQuickItem *a = v.h.item("boardCard:/w/a.txt");
        QQuickItem *b = v.h.item("boardCard:/w/b.txt");
        QQuickItem *done = v.h.item("boardColumn2");   // Doing; Done is off the 900 px window
        QVERIFY(a && b && done);

        QTest::mouseClick(&v.h.view, Qt::LeftButton, Qt::NoModifier, a->mapToScene(QPointF(40, 20)).toPoint());
        QTest::mouseClick(&v.h.view, Qt::LeftButton, Qt::ControlModifier, b->mapToScene(QPointF(40, 20)).toPoint());

        const QPoint from = b->mapToScene(QPointF(60, 30)).toPoint();
        const QPoint to = done->mapToScene(QPointF(done->width() / 2, done->height() / 2)).toPoint();
        QTest::mousePress(&v.h.view, Qt::LeftButton, Qt::NoModifier, from);
        for (int i = 1; i <= 12; ++i)
            QTest::mouseMove(&v.h.view, from + (to - from) * i / 12, 10);
        QTRY_VERIFY(v.root->property("dragging").toBool());
        QTest::mouseRelease(&v.h.view, Qt::LeftButton, Qt::NoModifier, to);

        QTRY_COMPARE(v.stub.callCount("setValue|"), 2);
        QVERIFY(v.stub.calls.contains("setValue|/w/a.txt|status|doing"));
        QVERIFY(v.stub.calls.contains("setValue|/w/b.txt|status|doing"));
        QTRY_COMPARE(v.status("boardStatus"), QStringLiteral("Status Doing applied to 2 files"));
        QVERIFY(!v.root->property("dragging").toBool());
    }

    void testBoardIsReadOnlyForRemoteAndShowsEmptyStates()
    {
        KView v;
        v.stub.definitions = {textDef("status", "Status", "enum", statusOptions())};
        v.query.setRows({fileRow("/w/a.txt", {{"status", "todo"}})});
        QVERIFY(v.load("src/qml/knowledge/KnowledgeBoardView.qml"));
        v.root->setProperty("readOnlyReason", "knowledge isn't stored for remote locations");
        QTRY_VERIFY(v.h.item("boardCard:/w/a.txt"));
        QTRY_VERIFY(v.h.item("boardReadOnly")->isVisible());
        v.root->forceActiveFocus();
        QTest::keyClick(&v.h.view, Qt::Key_Right, Qt::AltModifier | Qt::ShiftModifier);
        QCOMPARE(v.stub.callCount("setValue|"), 0);
        QVERIFY(v.status("boardStatus").startsWith("[!] Read-only"));

        // No enum property: the create prompt.
        KView e;
        QVERIFY(e.load("src/qml/knowledge/KnowledgeBoardView.qml"));
        QTRY_COMPARE(e.status("boardStateText"), QStringLiteral("Group files by a status. Create one?"));
        QVERIFY(e.h.item("boardCreateStatus")->isVisible());
        // A load error replaces it.
        e.query.m_error = "disk I/O error";
        emit e.query.errorChanged();
        QTRY_VERIFY(e.status("boardStateText").startsWith("[!] Couldn't load the board"));
    }

    void testCalendarGridTodayWeekendsAndMore()
    {
        KView v;
        const QString today = QDate::currentDate().toString(Qt::ISODate);
        v.stub.definitions = {textDef("due", "Due", "date")};
        QList<QVariantMap> rows;
        for (int i = 0; i < 5; ++i)
            rows << fileRow(QStringLiteral("/w/t%1.txt").arg(i), {{"due", today}});
        v.query.setRows(rows);
        QVERIFY(v.load("src/qml/knowledge/KnowledgeCalendarView.qml"));
        QTRY_VERIFY(v.h.item("calendarGrid")->isVisible());
        QTRY_VERIFY(v.h.item("calendarDay:" + today));
        QCOMPARE(v.root->property("cells").toList().size(), 42);
        QQuickItem *cell = v.h.item("calendarDay:" + today);
        // Today: ring + bold number + the word "Today", not colour alone.
        QQuickItem *badge = ViewHarness::findItem(cell, "dayBadge");
        QCOMPARE(badge->property("border").value<QObject *>()->property("width").toInt(), 2);
        QVERIFY(ViewHarness::findItem(cell, "todayLabel")->isVisible());
        QVERIFY(accessibleName(cell).contains("today"));
        // Three names, then "+2 more".
        QQuickItem *more = ViewHarness::findItem(cell, "calendarMore");
        QVERIFY(more && more->isVisible());
        QCOMPARE(more->property("text").toString(), QStringLiteral("+2 more"));

        // Weekend cells carry a shape mark and say so.
        int weekendCells = 0;
        for (const QVariant &c : v.root->property("cells").toList()) {
            QQuickItem *dayCell = v.h.item("calendarDay:" + c.toMap().value("date").toString());
            QQuickItem *mark = ViewHarness::findItem(dayCell, "weekendMark");
            if (mark && mark->isVisible()) {
                ++weekendCells;
                QVERIFY(accessibleName(dayCell).contains("weekend"));
            }
        }
        QVERIFY(weekendCells >= 6);
    }

    void testCalendarKeysDropAndReadOnlySource()
    {
        KView v;
        const QDate today = QDate::currentDate();
        v.stub.definitions = {textDef("due", "Due", "date")};
        v.query.setRows({fileRow("/w/a.txt", {{"due", today.toString(Qt::ISODate)}}), fileRow("/w/b.txt")});
        QVERIFY(v.load("src/qml/knowledge/KnowledgeCalendarView.qml"));
        QTRY_VERIFY(v.h.item("calendarGrid")->isVisible());
        v.root->forceActiveFocus();

        QTest::keyClick(&v.h.view, Qt::Key_Right);
        QCOMPARE(v.root->property("focusedDate").toString(), today.addDays(1).toString(Qt::ISODate));
        QTest::keyClick(&v.h.view, Qt::Key_Down);
        QCOMPARE(v.root->property("focusedDate").toString(), today.addDays(8).toString(Qt::ISODate));
        QTest::keyClick(&v.h.view, Qt::Key_PageDown);
        QCOMPARE(v.root->property("month").toInt(), today.addDays(8).addMonths(1).month() - 1);
        QTest::keyClick(&v.h.view, Qt::Key_T);
        QCOMPARE(v.root->property("focusedDate").toString(), today.toString(Qt::ISODate));
        QTest::keyClick(&v.h.view, Qt::Key_Return);                       // the day list
        QTRY_VERIFY(v.h.item("calendarDayList")->isVisible());
        QTest::keyClick(&v.h.view, Qt::Key_Escape);
        QTRY_VERIFY(!v.h.item("calendarDayList")->isVisible());
        QTRY_VERIFY(v.root->hasActiveFocus());

        // Dropping on a day sets the date-only value: one write, one report.
        const QString target = today.addDays(3).toString(Qt::ISODate);
        QVariant n;
        QMetaObject::invokeMethod(v.root, "dropOnDay", Q_RETURN_ARG(QVariant, n),
                                  Q_ARG(QVariant, QVariantList{"/w/b.txt"}), Q_ARG(QVariant, target));
        QCOMPARE(n.toInt(), 1);
        QVERIFY(v.stub.calls.contains("setValue|/w/b.txt|due|" + target));
        QTRY_COMPARE(v.status("calendarStatus"), QStringLiteral("Due %1 applied to 1 file").arg(target));

        // The Modified source is read-only: the drop is refused with the reason.
        v.root->setProperty("sourceKey", "mtime");
        QMetaObject::invokeMethod(v.root, "dropOnDay", Q_RETURN_ARG(QVariant, n),
                                  Q_ARG(QVariant, QVariantList{"/w/a.txt"}), Q_ARG(QVariant, target));
        QCOMPARE(n.toInt(), 0);
        QCOMPARE(v.stub.callCount("setValue|"), 1);
        QCOMPARE(v.status("calendarStatus"), QStringLiteral("[!] Modified date can't be changed here"));
    }

    void testCalendarWithoutADatePropertyShowsTheEmptyState()
    {
        KView v;
        v.query.setRows({fileRow("/w/a.txt")});
        QVERIFY(v.load("src/qml/knowledge/KnowledgeCalendarView.qml"));
        QTRY_COMPARE(v.status("calendarStateText"), QStringLiteral("No date property yet. Add one to plan files by date."));
        QVERIFY(!v.h.item("calendarGrid")->isVisible());
        QVERIFY(v.h.item("calendarUseModified")->isVisible());
    }

    void testGalleryRequestsPreviewsOnlyForVisibleCards()
    {
        KView v;
        v.stub.definitions = {textDef("shot", "Shot on", "date")};
        QList<QVariantMap> rows;
        for (int i = 0; i < 400; ++i) {
            QVariantMap r = fileRow(QStringLiteral("/w/img%1.png").arg(i, 3, 10, QLatin1Char('0')),
                                    {{"shot", "2026-11-0" + QString::number(1 + i % 9)}}, "image/png");
            r["rating"] = i % 6;
            rows << r;
        }
        v.query.setRows(rows);
        QVERIFY(v.load("src/qml/knowledge/KnowledgeGalleryView.qml"));
        QQuickItem *grid = v.h.item("galleryGrid");
        QTRY_COMPARE(grid->property("count").toInt(), 400);
        QTRY_VERIFY(v.root->property("previewRequests").toInt() > 0);
        QTest::qWait(400);                      // let any cache-buffer delegates appear
        const int requests = v.root->property("previewRequests").toInt();
        const int perRow = int(grid->width() / grid->property("cellWidth").toReal());
        const int rowsShown = int(grid->height() / grid->property("cellHeight").toReal()) + 2;
        QVERIFY2(requests <= perRow * rowsShown, qPrintable(QString::number(requests)));

        // S / M / L and captions.
        const int medium = v.root->property("cellSize").toInt();
        v.root->setProperty("size", "L");
        QVERIFY(v.root->property("cellSize").toInt() > medium);
        v.root->forceActiveFocus();
        QTest::keyClick(&v.h.view, Qt::Key_Minus, Qt::ControlModifier);
        QTest::keyClick(&v.h.view, Qt::Key_Minus, Qt::ControlModifier);
        QCOMPARE(v.root->property("size").toString(), QStringLiteral("S"));
        QTRY_VERIFY(v.h.item("galleryCard:/w/img001.png"));
        QQuickItem *caption = ViewHarness::findItem(v.h.item("galleryCard:/w/img001.png"), "galleryCaption");
        QVERIFY(caption && caption->property("text").toString().contains("2026-11-02"));

        // Arrows move in gallery order; Space previews with that order.
        QTest::keyClick(&v.h.view, Qt::Key_Right);
        QCOMPARE(grid->property("currentIndex").toInt(), 1);
        QSignalSpy preview(v.root, SIGNAL(previewRequested(QString,QVariant)));
        QTest::keyClick(&v.h.view, Qt::Key_Space);
        QCOMPARE(preview.count(), 1);
        QCOMPARE(preview.at(0).at(0).toString(), QStringLiteral("/w/img001.png"));
        const QVariantList order = preview.at(0).at(1).toList();
        QCOMPARE(order.size(), 400);
        QCOMPARE(order.at(2).toString(), QStringLiteral("/w/img002.png"));
    }

    void testCtrl456SwitchKnowledgeViewsInTheWindow()
    {
        App app;
        QVERIFY(app.load());
        app.knowledge.definitions = {textDef("status", "Status", "enum", statusOptions())};
        QTest::qWait(200);
        QTest::keyClick(app.window, Qt::Key_4, Qt::ControlModifier);
        QTRY_COMPARE(app.query.m_viewType, QStringLiteral("board"));
        QCOMPARE(app.query.refreshes, 1);
        const QVariantList clauses = app.query.m_query.value("all").toList();
        QCOMPARE(clauses.size(), 1);
        QCOMPARE(clauses.at(0).toMap().value("op").toString(), QStringLiteral("prefix"));
        QVERIFY(clauses.at(0).toMap().value("value").toString().endsWith("/"));
        QTRY_VERIFY(app.item("knowledgeBoardView"));
        QQuickItem *board = app.item("knowledgeBoardView");
        QTRY_VERIFY(board->isVisible());
        QTRY_VERIFY(inside(app.window->activeFocusItem(), board));

        QTest::keyClick(app.window, Qt::Key_5, Qt::ControlModifier);       // another view keeps the query
        QTRY_COMPARE(app.query.m_viewType, QStringLiteral("calendar"));
        QTRY_VERIFY(app.item("knowledgeCalendarView"));
        QTest::keyClick(app.window, Qt::Key_5, Qt::ControlModifier);       // same key: back to files
        QTRY_COMPARE(app.query.m_viewType, QStringLiteral("list"));

        QTest::keyClick(app.window, Qt::Key_6, Qt::ControlModifier);
        QTRY_VERIFY(app.item("knowledgeGalleryView"));
        QTest::keyClick(app.window, Qt::Key_3, Qt::ControlModifier);       // a file view leaves it
        QTRY_COMPARE(app.query.m_viewType, QStringLiteral("list"));
        QQuickItem *view = app.activeSubView();
        QTRY_VERIFY(view && view->isVisible());
    }
    // ── Task 8 fix round ──────────────────────────────────────────────────
    void testBoardAndCalendarPageThroughLargeFolders()
    {
        auto makeRows = [](int n, bool dated) {
            QList<QVariantMap> rows;
            for (int i = 0; i < n; ++i)
                rows << fileRow(QStringLiteral("/w/f%1.txt").arg(i, 3, 10, QLatin1Char('0')),
                                dated ? QVariantMap{{"due", QDate::currentDate().toString(Qt::ISODate)}}
                                      : QVariantMap{{"status", i % 2 ? "todo" : "done"}});
            return rows;
        };
        {
            KView v;
            v.stub.definitions = {textDef("status", "Status", "enum", statusOptions())};
            QList<QVariantMap> rows = makeRows(450, false);
            v.query.setRows(rows.mid(0, 200));
            v.query.rest = rows.mid(200);
            QVERIFY(v.load("src/qml/knowledge/KnowledgeBoardView.qml"));
            QTRY_COMPARE(v.root->property("rows").toList().size(), 450);   // every page, not the first 200
            int cards = 0;
            for (const QVariant &c : v.root->property("columns").toList())
                cards += c.toMap().value("cards").toList().size();
            QCOMPARE(cards, 450);
            QTRY_VERIFY(!v.h.item("boardCoverage")->isVisible());
        }
        {
            KView v;                                               // bounded, and it says so
            v.stub.definitions = {textDef("status", "Status", "enum", statusOptions())};
            QList<QVariantMap> rows = makeRows(450, false);
            v.query.setRows(rows.mid(0, 200));
            v.query.rest = rows.mid(200);
            QVERIFY(v.h.load("src/qml/knowledge/KnowledgeBoardView.qml", "harnessModel"));
            v.root = v.h.view.rootObject();
            v.root->setProperty("maxRows", 300);
            v.root->setProperty("service", QVariant::fromValue(static_cast<QObject *>(&v.stub)));
            v.root->setProperty("queryModel", QVariant::fromValue(static_cast<QObject *>(&v.query)));
            QTRY_COMPARE(v.root->property("rows").toList().size(), 400);
            QTest::qWait(100);
            QCOMPARE(v.query.list.size(), 400);                    // stopped loading at the bound
            QTRY_VERIFY(v.h.item("boardCoverage")->isVisible());
            QCOMPARE(v.status("boardCoverage"),
                     QStringLiteral("[!] Showing the first 400 of 450 files. Narrow the folder to see the rest."));
        }
        {
            KView v;
            v.stub.definitions = {textDef("due", "Due", "date")};
            QList<QVariantMap> rows = makeRows(260, true);
            v.query.setRows(rows.mid(0, 200));
            v.query.rest = rows.mid(200);
            QVERIFY(v.load("src/qml/knowledge/KnowledgeCalendarView.qml"));
            QTRY_COMPARE(v.root->property("rows").toList().size(), 260);
            const QString today = QDate::currentDate().toString(Qt::ISODate);
            QTRY_COMPARE(v.root->property("byDate").toMap().value(today).toList().size(), 260);
            QTRY_VERIFY(!v.h.item("calendarCoverage")->isVisible());
        }
    }

    void testGalleryKeepsKeyboardPositionWhenRowsArrive()
    {
        KView v;
        QList<QVariantMap> rows;
        for (int i = 0; i < 30; ++i)
            rows << fileRow(QStringLiteral("/w/p%1.png").arg(i, 2, 10, QLatin1Char('0')), {}, "image/png");
        v.query.setRows(rows);
        QVERIFY(v.load("src/qml/knowledge/KnowledgeGalleryView.qml"));
        QQuickItem *grid = v.h.item("galleryGrid");
        QTRY_COMPARE(grid->property("count").toInt(), 30);
        QCOMPARE(grid->property("currentIndex").toInt(), 0);
        grid->forceActiveFocus();                       // GridView's own key navigation (C++ setter)
        for (int i = 0; i < 3; ++i)
            QTest::keyClick(&v.h.view, Qt::Key_Right);
        QCOMPARE(grid->property("currentIndex").toInt(), 3);
        v.query.appendRow(fileRow("/w/zz.png", {}, "image/png"));
        QTRY_COMPARE(grid->property("count").toInt(), 31);
        QCOMPARE(grid->property("currentIndex").toInt(), 3);
    }

    void testSameFileViewKeyLeavesKnowledgeView()
    {
        App app;
        QVERIFY(app.load());
        QTest::qWait(200);
        QTest::keyClick(app.window, Qt::Key_3, Qt::ControlModifier);       // the tab is now "detailed"
        QTest::qWait(50);
        QTest::keyClick(app.window, Qt::Key_4, Qt::ControlModifier);
        QTRY_COMPARE(app.query.m_viewType, QStringLiteral("board"));
        QTest::keyClick(app.window, Qt::Key_3, Qt::ControlModifier);       // same mode: no viewModeChanged
        QTRY_COMPARE(app.query.m_viewType, QStringLiteral("list"));
        QQuickItem *view = app.activeSubView();
        QTRY_VERIFY(view && view->isVisible());
        QTRY_VERIFY(inside(app.window->activeFocusItem(), view));
    }

    void testEmptyStateButtonsCreateTheProperty()
    {
        App app;
        QVERIFY(app.load());
        QTest::qWait(200);
        QTest::keyClick(app.window, Qt::Key_4, Qt::ControlModifier);
        QTRY_VERIFY(app.item("boardCreateStatus") && app.item("boardCreateStatus")->isVisible());
        QQuickItem *button = app.item("boardCreateStatus");
        // Emitted directly: no window-level test here can deliver synthetic
        // mouse clicks offscreen; the button → inspector → define chain is the point.
        QVERIFY(QMetaObject::invokeMethod(button, "clicked"));
        QTRY_COMPARE(app.knowledge.callCount("defineProperty|status|enum"), 1);

        QTest::keyClick(app.window, Qt::Key_5, Qt::ControlModifier);
        QTRY_VERIFY(app.item("calendarCreateDate") && app.item("calendarCreateDate")->isVisible());
        button = app.item("calendarCreateDate");
        QVERIFY(QMetaObject::invokeMethod(button, "clicked"));
        QTRY_COMPARE(app.knowledge.callCount("defineProperty|due|date"), 1);
    }

    void testFolderScopeResolvesSymlinksAndGuardsArchives()
    {
        App app;
        QVERIFY(app.load());
        QTemporaryDir tmp;
        QVERIFY(QDir(tmp.path()).mkdir("real"));
        const QString link = tmp.filePath("alias");
        QVERIFY(QFile::link(tmp.filePath("real"), link));
        QVariant q;
        QVERIFY(QMetaObject::invokeMethod(app.window, "knowledgeFolderQuery", Q_RETURN_ARG(QVariant, q),
                                          Q_ARG(QVariant, link)));
        const QString prefix = q.toMap().value("all").toList().at(0).toMap().value("value").toString();
        QCOMPARE(prefix, QFileInfo(tmp.filePath("real")).canonicalFilePath() + "/");

        QVariant pane;
        QVERIFY(QMetaObject::invokeMethod(app.window, "activeFileView", Q_RETURN_ARG(QVariant, pane)));
        QObject *container = pane.value<QObject *>();
        QVERIFY(container);
        auto reason = [&](const QString &p) {
            QVariant r;
            QMetaObject::invokeMethod(container, "readOnlyReasonFor", Q_RETURN_ARG(QVariant, r), Q_ARG(QVariant, p));
            return r.toString();
        };
        QCOMPARE(reason(tmp.path()), QString());
        QCOMPARE(reason("file://" + tmp.path()), QString());               // file:// is local
        QVERIFY(reason("sftp://host/srv").contains("remote"));
        QVERIFY(reason("trash:///").contains("trash"));
        QVERIFY(reason("archive:///tmp/a.zip").contains("archives"));
        QVERIFY(reason(tmp.path() + "/bundle.tar.gz/inner").contains("archives"));
        QVERIFY(reason("/run/user/1000/gvfs/archive:host=file%253A%252F%252F%252Ftmp%252Fa.zip/x").contains("archives"));
    }

    // ── Task 7c: list-type saved views ────────────────────────────────────
private:
    static QVariantMap taggedRow(const QString &path, int tagCount, int rating)
    {
        QVariantMap r = fileRow(path);
        QVariantList tags;
        for (int i = 0; i < tagCount; ++i)
            tags << QVariantMap{{"tag_id", QStringLiteral("t%1").arg(i)}, {"name", QStringLiteral("tag%1").arg(i)},
                                {"color_slot", i}};
        r["tags"] = tags;
        r["rating"] = rating;
        r["mtime"] = 1764000000000.0;
        return r;
    }
    static bool shown(QQuickItem *item) { return item && item->isVisible(); }

private slots:
    void testKnowledgeListRowsKeysAndSignals()
    {
        KView v;
        QList<QVariantMap> rows;
        rows << taggedRow("/w/docs/a.txt", 5, 4) << taggedRow("/w/docs/b.txt", 1, 0);
        for (int i = 0; i < 60; ++i)
            rows << fileRow(QStringLiteral("/w/more/f%1.txt").arg(i, 2, 10, QLatin1Char('0')));
        v.query.setRows(rows);
        QVERIFY(v.load("src/qml/knowledge/KnowledgeListView.qml"));
        QQuickItem *list = v.h.item("knowledgeList");
        QVERIFY(list);
        QTRY_COMPARE(list->property("count").toInt(), 62);
        QCOMPARE(v.status("knowledgeListStateText"), QString());

        // Fixed row height; chips stop at three plus "+N"; stars; details.
        QQuickItem *a = nullptr;
        QTRY_VERIFY((a = v.h.item("knowledgeListRow:/w/docs/a.txt")));
        QCOMPARE(int(a->height()), v.root->property("rowHeight").toInt());
        QQuickItem *b = v.h.item("knowledgeListRow:/w/docs/b.txt");
        QVERIFY(b);
        QCOMPARE(int(b->height()), int(a->height()));
        int chips = 0;
        std::function<void(QQuickItem *)> countChips = [&](QQuickItem *it) {
            if (it->objectName() == QLatin1String("knowledgeListTag"))
                ++chips;
            for (QQuickItem *c : it->childItems())
                countChips(c);
        };
        countChips(a);
        QCOMPARE(chips, 3);
        QQuickItem *more = ViewHarness::findItem(a, "knowledgeListMoreTags");
        QVERIFY(shown(more));
        QCOMPARE(more->property("text").toString(), QStringLiteral("+2"));
        QCOMPARE(ViewHarness::findItem(a, "knowledgeListRating")->property("text").toString(), QStringLiteral("★★★★"));
        QVERIFY(!ViewHarness::findItem(b, "knowledgeListMoreTags")->isVisible());
        QVERIFY(!ViewHarness::findItem(b, "knowledgeListRating")->isVisible());
        QVERIFY(ViewHarness::findItem(a, "knowledgeListDetails")->property("text").toString().startsWith("/w/docs"));
        const QString name = accessibleName(a);
        QVERIFY2(name.startsWith(QStringLiteral("a.txt, /w/docs")), qPrintable(name));
        QVERIFY(name.contains(QStringLiteral("rated 4 of 5")));
        QVERIFY(name.contains(QStringLiteral("tags tag0, tag1, tag2, tag3, tag4")));

        // Keys: Down / Up / End / Home / PageDown / PageUp.
        v.root->forceActiveFocus();
        QCOMPARE(list->property("currentIndex").toInt(), 0);
        QTest::keyClick(&v.h.view, Qt::Key_Down);
        QCOMPARE(list->property("currentIndex").toInt(), 1);
        QTest::keyClick(&v.h.view, Qt::Key_Up);
        QTest::keyClick(&v.h.view, Qt::Key_Up);                             // clamps at the top
        QCOMPARE(list->property("currentIndex").toInt(), 0);
        QTest::keyClick(&v.h.view, Qt::Key_End);
        QCOMPARE(list->property("currentIndex").toInt(), 61);
        QTest::keyClick(&v.h.view, Qt::Key_Home);
        QCOMPARE(list->property("currentIndex").toInt(), 0);
        QTest::keyClick(&v.h.view, Qt::Key_PageDown);
        const int paged = list->property("currentIndex").toInt();
        QVERIFY2(paged > 1, qPrintable(QString::number(paged)));
        QTest::keyClick(&v.h.view, Qt::Key_PageUp);
        QCOMPARE(list->property("currentIndex").toInt(), 0);

        // Space previews in list order; Return opens.
        QTest::keyClick(&v.h.view, Qt::Key_Down);
        QSignalSpy preview(v.root, SIGNAL(previewRequested(QString,QVariant)));
        QSignalSpy opened(v.root, SIGNAL(fileActivated(QString,bool)));
        QTest::keyClick(&v.h.view, Qt::Key_Space);
        QCOMPARE(preview.count(), 1);
        QCOMPARE(preview.at(0).at(0).toString(), QStringLiteral("/w/docs/b.txt"));
        QCOMPARE(preview.at(0).at(1).toList().size(), 62);
        QTest::keyClick(&v.h.view, Qt::Key_Return);
        QCOMPARE(opened.count(), 1);
        QCOMPARE(opened.at(0).at(0).toString(), QStringLiteral("/w/docs/b.txt"));
    }

    void testKnowledgeListPagesThroughTheModel()
    {
        KView v;
        QList<QVariantMap> rows;
        for (int i = 0; i < 250; ++i)
            rows << fileRow(QStringLiteral("/w/p%1.txt").arg(i, 3, 10, QLatin1Char('0')));
        v.query.setRows(rows.mid(0, 200));
        v.query.rest = rows.mid(200);
        QVERIFY(v.load("src/qml/knowledge/KnowledgeListView.qml"));
        QQuickItem *list = v.h.item("knowledgeList");
        QTRY_COMPARE(list->property("count").toInt(), 200);
        v.root->forceActiveFocus();
        QTest::keyClick(&v.h.view, Qt::Key_End);
        QTRY_COMPARE(list->property("count").toInt(), 250);
        QVERIFY(v.query.loadMores >= 1);
    }

    void testKnowledgeListEmptyLoadingAndErrorStates()
    {
        KView v;
        QVERIFY(v.load("src/qml/knowledge/KnowledgeListView.qml"));
        QTRY_COMPARE(v.status("knowledgeListStateText"),
                     QStringLiteral("Nothing here yet. Files appear once they have tags, a rating or properties."));
        QVERIFY(!v.h.item("knowledgeList")->isVisible());
        v.root->setProperty("readOnlyReason", "knowledge isn't stored for remote locations");
        QTRY_COMPARE(v.status("knowledgeListStateText"),
                     QStringLiteral("No knowledge here: knowledge isn't stored for remote locations."));
        v.query.setProperty("loading", true);
        QTRY_COMPARE(v.status("knowledgeListStateText"), QStringLiteral("Loading…"));
        v.query.setProperty("loading", false);
        v.query.setProperty("error", "database is locked");
        QTRY_COMPARE(v.status("knowledgeListStateText"), QStringLiteral("[!] Couldn't load the list: database is locked"));
        v.query.setProperty("error", QString());
        v.query.setRows({fileRow("/w/a.txt")});
        QTRY_COMPARE(v.status("knowledgeListStateText"), QString());
        QTRY_VERIFY(v.h.item("knowledgeList")->isVisible());
    }

    void testListSavedViewShowsTheListAndCtrl123LeaveIt()
    {
        App app;
        QVERIFY(app.load());
        app.query.setRows({taggedRow("/w/docs/a.txt", 2, 3), fileRow("/w/docs/b.txt")});
        QTest::qWait(200);
        QCOMPARE(app.query.m_viewType, QStringLiteral("list"));

        auto enterList = [&] {
            QVERIFY(QMetaObject::invokeMethod(app.window, "activateKnowledgeListView"));
            QVERIFY(app.window->property("knowledgeViewActive").toBool());
            QCOMPARE(app.query.m_viewType, QStringLiteral("list"));
            QTRY_VERIFY(shown(app.item("knowledgeListView")));
            QTRY_VERIFY(shown(app.item("knowledgeListRow:/w/docs/a.txt")));
            QVERIFY(shown(app.item("knowledgeListRow:/w/docs/b.txt")));
            QTRY_VERIFY(inside(app.window->activeFocusItem(), app.item("knowledgeListView")));
            QQuickItem *files = app.activeSubView();
            QVERIFY(!files || !files->isVisible());
        };
        auto inFiles = [&] {
            QTRY_VERIFY(!app.window->property("knowledgeViewActive").toBool());
            QTRY_VERIFY(!shown(app.item("knowledgeListView")));
            QQuickItem *view = app.activeSubView();
            QTRY_VERIFY(view && view->isVisible());
            QTRY_VERIFY(inside(app.window->activeFocusItem(), view));
        };

        enterList();
        QTest::keyClick(app.window, Qt::Key_3, Qt::ControlModifier);       // another file view
        inFiles();
        enterList();
        QTest::keyClick(app.window, Qt::Key_3, Qt::ControlModifier);       // same mode: no viewModeChanged
        inFiles();
        enterList();
        QTest::keyClick(app.window, Qt::Key_1, Qt::ControlModifier);
        inFiles();
        QCOMPARE(app.query.m_viewType, QStringLiteral("list"));

        // Board from the list, then the same key: back to files, not the list.
        enterList();
        QTest::keyClick(app.window, Qt::Key_4, Qt::ControlModifier);
        QTRY_COMPARE(app.query.m_viewType, QStringLiteral("board"));
        QVERIFY(!app.window->property("knowledgeViewActive").toBool());
        QTest::keyClick(app.window, Qt::Key_4, Qt::ControlModifier);
        QTRY_COMPARE(app.query.m_viewType, QStringLiteral("list"));
        inFiles();

        // The inverse function too.
        enterList();
        QVERIFY(QMetaObject::invokeMethod(app.window, "deactivateKnowledgeListView"));
        inFiles();
    }

    void testKnowledgeListIgnoresHiddenFileSelectionForDelete()
    {
        App app;
        app.useUndoProbe = true;
        QVERIFY(app.home.isValid());
        app.initialFilePath = app.home.path();
        const QString path = app.home.filePath(QStringLiteral("selected-before-list.txt"));
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("safe test file");
        file.close();
        QVERIFY(app.load());

        QTRY_COMPARE(app.fileModel->rootPath(), app.home.path());
        int selectedRow = -1;
        QTRY_VERIFY(([&] {
            for (int row = 0; row < app.fileModel->rowCount(); ++row) {
                if (app.fileModel->filePath(row) == path) {
                    selectedRow = row;
                    return true;
                }
            }
            return false;
        })());

        QQuickItem *fileView = app.activeSubView();
        QVERIFY(fileView);
        fileView->setProperty("selectedIndices", QVariantList{selectedRow});
        QVariant selectedValue;
        QVERIFY(QMetaObject::invokeMethod(app.window, "getSelectedPaths",
            Q_RETURN_ARG(QVariant, selectedValue), Q_ARG(QVariant, QStringLiteral("primary"))));
        QCOMPARE(selectedValue.toStringList(), QStringList{path});
        QVERIFY(QMetaObject::invokeMethod(app.window, "updateSelectionStatus"));
        QCOMPARE(app.window->property("currentSelectedCount").toInt(), 1);

        QVERIFY(QMetaObject::invokeMethod(app.window, "activateKnowledgeListView"));
        QTRY_VERIFY(app.window->property("knowledgeViewActive").toBool());
        QVERIFY(QMetaObject::invokeMethod(app.window, "getSelectedPaths",
            Q_RETURN_ARG(QVariant, selectedValue), Q_ARG(QVariant, QStringLiteral("primary"))));
        QVERIFY(selectedValue.toStringList().isEmpty());
        QVERIFY(QMetaObject::invokeMethod(app.window, "getSelectedItems",
            Q_RETURN_ARG(QVariant, selectedValue), Q_ARG(QVariant, QStringLiteral("primary"))));
        QVERIFY(selectedValue.toList().isEmpty());
        QCOMPARE(app.window->property("currentSelectedCount").toInt(), 0);
        QVERIFY(fileView->property("selectedIndices").toList().isEmpty());

        QTest::keyClick(app.window, Qt::Key_Delete);
        QTest::qWait(100);
        QCOMPARE(app.undoProbe.trashCalls, 0);
        QVERIFY(QFileInfo::exists(path));

        QVERIFY(QMetaObject::invokeMethod(app.window, "deactivateKnowledgeListView"));
        fileView->setProperty("selectedIndices", QVariantList{selectedRow});
        QVERIFY(QMetaObject::invokeMethod(app.window, "setKnowledgeView",
            Q_ARG(QVariant, QStringLiteral("board"))));
        QTRY_COMPARE(app.query.m_viewType, QStringLiteral("board"));
        QVERIFY(app.window->property("knowledgeOverlayActive").toBool());
        QVERIFY(QMetaObject::invokeMethod(app.window, "getSelectedPaths",
            Q_RETURN_ARG(QVariant, selectedValue), Q_ARG(QVariant, QStringLiteral("primary"))));
        QVERIFY(selectedValue.toStringList().isEmpty());
        QCOMPARE(app.window->property("currentSelectedCount").toInt(), 0);
        QVERIFY(fileView->property("selectedIndices").toList().isEmpty());
        QTest::keyClick(app.window, Qt::Key_Delete);
        QTest::qWait(100);
        QCOMPARE(app.undoProbe.trashCalls, 0);
        QVERIFY(QFileInfo::exists(path));

        QVERIFY(QMetaObject::invokeMethod(app.window, "setKnowledgeView",
            Q_ARG(QVariant, QStringLiteral("board")))); // toggles back to file mode
        QTRY_COMPARE(app.query.m_viewType, QStringLiteral("list"));
        QVERIFY(!app.window->property("knowledgeOverlayActive").toBool());
        fileView->setProperty("selectedIndices", QVariantList{selectedRow});
        QTest::keyClick(app.window, Qt::Key_Delete);
        QTRY_COMPARE(app.undoProbe.trashCalls, 1);
        QCOMPARE(app.undoProbe.trashedPaths, QStringList{path});
        QVERIFY(QFileInfo::exists(path)); // the probe records the action without touching disk
    }

    void testListEnterOpensThroughTheWindow()
    {
        App app;
        QVERIFY(app.load());
        // An executable: the window's open path asks first instead of launching anything.
        const QString path = app.home.filePath("run-me.sh");
        QFile f(path);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write("#!/bin/sh\n");
        f.close();
        QVERIFY(f.setPermissions(f.permissions() | QFileDevice::ExeOwner));
        app.query.setRows({fileRow(path)});
        QTest::qWait(200);
        QVariant pane;
        QVERIFY(QMetaObject::invokeMethod(app.window, "activeFileView", Q_RETURN_ARG(QVariant, pane)));
        QSignalSpy activated(pane.value<QObject *>(), SIGNAL(fileActivated(QString,bool)));
        QVERIFY(QMetaObject::invokeMethod(app.window, "activateKnowledgeListView"));
        QTRY_VERIFY(shown(app.item("knowledgeListRow:" + path)));
        QTRY_VERIFY(inside(app.window->activeFocusItem(), app.item("knowledgeListView")));
        QTest::keyClick(app.window, Qt::Key_Return);
        QTRY_COMPARE(activated.count(), 1);
        QCOMPARE(activated.at(0).at(0).toString(), path);
        QCOMPARE(activated.at(0).at(1).toBool(), false);
        QTRY_COMPARE(app.window->property("runCandidatePath").toString(), path);
    }

    void testListViewTypeAloneKeepsTheFileView()
    {
        App app;
        QVERIFY(app.load());
        app.query.setRows({fileRow("/w/docs/a.txt")});
        QTest::qWait(300);
        QCOMPARE(app.query.m_viewType, QStringLiteral("list"));            // the model's default
        QVERIFY(!app.window->property("knowledgeViewActive").toBool());
        QVERIFY(!shown(app.item("knowledgeListView")));
        QVERIFY(!app.item("knowledgeListRow:/w/docs/a.txt"));
        QQuickItem *view = app.activeSubView();
        QTRY_VERIFY(view && view->isVisible());
    }

    void testKnowledgeQueryEditorValidatesAndBuildsAst()
    {
        ViewHarness h;
        QVERIFY(h.load(QStringLiteral("src/qml/knowledge/KnowledgeQueryEditor.qml"), "query"));
        QQuickItem *editor = h.view.rootObject();
        QVERIFY(editor);
        editor->setProperty("definitions", QVariantList{
            QVariantMap{{"key", "status"}, {"label", "Status"}, {"value_type", "text"}}
        });
        editor->setProperty("groupMode", QStringLiteral("any"));
        editor->setProperty("clauses", QVariantList{
            QVariantMap{{"kind", "rating"}, {"op", "gte"}, {"value", 3}},
            QVariantMap{{"kind", "tag"}, {"op", "has_any"}, {"value", "a, b"}},
            QVariantMap{{"kind", "property"}, {"key", "status"}, {"op", "eq"}, {"value", "ready"}}
        });
        QVariant valid;
        QVERIFY(QMetaObject::invokeMethod(editor, "validate", Q_RETURN_ARG(QVariant, valid)));
        QVERIFY(valid.toBool());

        QVariant astValue;
        QVERIFY(QMetaObject::invokeMethod(editor, "buildQuery", Q_RETURN_ARG(QVariant, astValue)));
        const QVariantMap ast = astValue.toMap();
        QCOMPARE(ast.value("version").toInt(), 1);
        const QVariantList any = ast.value("any").toList();
        QCOMPARE(any.size(), 3);
        QCOMPARE(any.at(0).toMap().value("field").toString(), QStringLiteral("rating"));
        QCOMPARE(any.at(1).toMap().value("field").toString(), QStringLiteral("tag"));
        QCOMPARE(any.at(1).toMap().value("value").toList(), QVariantList({"a", "b"}));
        QCOMPARE(any.at(2).toMap().value("key").toString(), QStringLiteral("status"));

        editor->setProperty("query", QVariantMap{{"version", 1}, {"all", QVariantList{
            QVariantMap{{"field", "tag"}, {"op", "has_all"},
                {"value", QVariantList{"a", "b"}}}
        }}});
        QCOMPARE(editor->property("clauses").toList().first().toMap().value("value").toString(),
            QStringLiteral("a, b"));

        editor->setProperty("definitions", QVariantList{
            QVariantMap{{"key", "amount"}, {"label", "Amount"}, {"value_type", "number"}},
            QVariantMap{{"key", "enabled"}, {"label", "Enabled"}, {"value_type", "boolean"}}
        });
        editor->setProperty("groupMode", QStringLiteral("all"));
        editor->setProperty("clauses", QVariantList{
            QVariantMap{{"kind", "property"}, {"key", "amount"}, {"op", "gte"}, {"value", "2.5"}},
            QVariantMap{{"kind", "property"}, {"key", "enabled"}, {"op", "eq"}, {"value", "true"}}
        });
        QVariant typedValid;
        QVERIFY(QMetaObject::invokeMethod(editor, "validate", Q_RETURN_ARG(QVariant, typedValid)));
        QVERIFY(typedValid.toBool());
        QVariant typedAstValue;
        QVERIFY(QMetaObject::invokeMethod(editor, "buildQuery", Q_RETURN_ARG(QVariant, typedAstValue)));
        const QVariantList typedClauses = typedAstValue.toMap().value("all").toList();
        QCOMPARE(typedClauses.at(0).toMap().value("value").toDouble(), 2.5);
        QCOMPARE(typedClauses.at(1).toMap().value("value").toBool(), true);

        editor->setProperty("clauses", QVariantList{
            QVariantMap{{"kind", "property"}, {"key", ""}, {"op", "eq"}, {"value", "x"}}
        });
        QVariant invalid;
        QVERIFY(QMetaObject::invokeMethod(editor, "validate", Q_RETURN_ARG(QVariant, invalid)));
        QVERIFY(!invalid.toBool());
        QVERIFY(editor->property("validationError").toString().contains(QStringLiteral("property")));
    }

    void testKnowledgeQueryTypingKeepsFocus()
    {
        ViewHarness h;
        QVERIFY(h.load(QStringLiteral("src/qml/knowledge/KnowledgeQueryEditor.qml"), "query"));
        QQuickItem *editor = h.view.rootObject();
        QVERIFY(editor);
        editor->setProperty("query", QVariantMap{});
        editor->setProperty("clauses", QVariantList{
            QVariantMap{{"kind", "rating"}, {"op", "gte"}, {"value", ""}}
        });
        QQuickItem *field = h.item("queryValueInput_0");
        QVERIFY(field);
        const auto input = qobject_cast<QQuickItem *>(field->property("inputItem").value<QObject *>());
        QVERIFY(input);
        input->forceActiveFocus();
        QTRY_VERIFY(input->hasActiveFocus());
        typeText(&h.view, "12");
        QTRY_COMPARE(field->property("text").toString(), QStringLiteral("12"));
        QVERIFY(input->hasActiveFocus());

        QVariant astValue;
        QVERIFY(QMetaObject::invokeMethod(editor, "buildQuery", Q_RETURN_ARG(QVariant, astValue)));
        QCOMPARE(astValue.toMap().value("all").toList().first().toMap().value("value").toInt(), 12);
    }

    void testSavedViewDeleteRequiresConfirmation()
    {
        ViewHarness h;
        SavedViewsStub views;
        views.rows << QVariantMap{{"view_id", "view-one"}, {"name", "Research"},
            {"view_type", "board"}, {"scope", "all"}, {"query", QVariantMap{}},
            {"presentation", QVariantMap{}}};
        KnowledgeStub service;
        QueryModelStub query;
        QVERIFY(h.load(QStringLiteral("src/qml/knowledge/SavedViewsBar.qml"), "queryModel"));
        QQuickItem *bar = h.view.rootObject();
        bar->setProperty("viewsModel", QVariant::fromValue(static_cast<QObject *>(&views)));
        bar->setProperty("service", QVariant::fromValue(static_cast<QObject *>(&service)));
        bar->setProperty("queryModel", QVariant::fromValue(static_cast<QObject *>(&query)));
        QTRY_VERIFY(bar->isVisible());

        QQuickItem *chip = ViewHarness::findItem(h.view.contentItem(), QStringLiteral("savedViewChip_view-one"));
        QVERIFY(chip);
        chip->forceActiveFocus();
        QTRY_VERIFY(chip->hasActiveFocus());
        QTest::keyClick(&h.view, Qt::Key_Delete);
        QQuickItem *dialog = ViewHarness::findItem(h.view.contentItem(),
            QStringLiteral("confirmDeleteSavedViewDialog"));
        QTRY_VERIFY(dialog && dialog->isVisible());
        QCOMPARE(views.removeCalls, 0);

        QQuickItem *confirm = ViewHarness::findItem(h.view.contentItem(), QStringLiteral("confirmDeleteSavedView"));
        QVERIFY(confirm);
        QTest::mouseClick(&h.view, Qt::LeftButton, {}, h.center(confirm));
        QCOMPARE(views.removeCalls, 1);
        QCOMPARE(views.removedId, QStringLiteral("view-one"));
        QVERIFY(views.rows.isEmpty());
    }

    void testFolderSavedViewUsesCanonicalPathAndLeavesQueryUnwrapped()
    {
        QTemporaryDir paths;
        QVERIFY(paths.isValid());
        const QString realFolder = paths.filePath("real-folder");
        QVERIFY(QDir().mkpath(realFolder));
        const QString aliasFolder = paths.filePath("folder-alias");
        QVERIFY(QFile::link(realFolder, aliasFolder));
        const QString canonical = QFileInfo(aliasFolder).canonicalFilePath();
        QVERIFY(!canonical.isEmpty());

        ViewHarness h;
        SavedViewsStub views;
        views.rows << QVariantMap{{"view_id", "folder-view"}, {"name", "Folder board"},
            {"view_type", "board"}, {"scope", "folder"},
            {"query", QVariantMap{{"version", 1}, {"all", QVariantList{
                QVariantMap{{"field", "path"}, {"op", "prefix"}, {"value", canonical + "/"}},
                QVariantMap{{"field", "rating"}, {"op", "gte"}, {"value", 3}}
            }}}},
            {"presentation", QVariantMap{{"scope", "folder"}, {"scopePath", canonical}}}};
        KnowledgeStub service;
        QueryModelStub query;
        QVERIFY(h.load(QStringLiteral("src/qml/knowledge/SavedViewsBar.qml"), "queryModel"));
        QQuickItem *bar = h.view.rootObject();
        bar->setProperty("viewsModel", QVariant::fromValue(static_cast<QObject *>(&views)));
        bar->setProperty("service", QVariant::fromValue(static_cast<QObject *>(&service)));
        bar->setProperty("queryModel", QVariant::fromValue(static_cast<QObject *>(&query)));
        bar->setProperty("currentPath", aliasFolder);
        QTRY_VERIFY(bar->isVisible());
        QCOMPARE(service.pathKeyFor(aliasFolder), canonical);
        QCOMPARE(service.pathKeyFor(canonical + "/"), canonical);
        QVariant strippedValue;
        QVERIFY(QMetaObject::invokeMethod(bar, "stripStoredScope", Q_RETURN_ARG(QVariant, strippedValue),
            Q_ARG(QVariant, views.rows.first().value("query")), Q_ARG(QVariant, canonical)));
        QCOMPARE(strippedValue.toMap().value("all").toList().size(), 1);
        QVERIFY(QMetaObject::invokeMethod(bar, "activateView", Q_ARG(QVariant, 0)));
        QCOMPARE(query.viewType(), QStringLiteral("board"));
        QVariant snapshotValue;
        QVERIFY(QMetaObject::invokeMethod(bar, "currentSnapshot", Q_RETURN_ARG(QVariant, snapshotValue)));
        QCOMPARE(snapshotValue.toMap().value("view_type").toString(), QStringLiteral("board"));
        const QVariantMap unwrapped = bar->property("currentQuery").toMap();
        const QVariantList userClauses = unwrapped.value("all").toList();
        QCOMPARE(userClauses.size(), 1);
        QCOMPARE(userClauses.first().toMap().value("field").toString(), QStringLiteral("rating"));

        QVariant scopedValue;
        QVERIFY(QMetaObject::invokeMethod(bar, "queryForCurrentScope", Q_RETURN_ARG(QVariant, scopedValue)));
        const QVariantList scopedClauses = scopedValue.toMap().value("all").toList();
        QCOMPARE(scopedClauses.size(), 2);
        QCOMPARE(scopedClauses.first().toMap().value("value").toString(), canonical + "/");

        bar->setProperty("currentQuery", QVariantMap{});
        QVariant emptyScopeValue;
        QVERIFY(QMetaObject::invokeMethod(bar, "queryForCurrentScope",
            Q_RETURN_ARG(QVariant, emptyScopeValue)));
        QCOMPARE(emptyScopeValue.toMap().value("all").toList().size(), 1);

        bar->setProperty("currentPath", realFolder);
        QTRY_COMPARE(views.activeViewId(), QStringLiteral("folder-view"));
        const QString otherFolder = paths.filePath("other-folder");
        QVERIFY(QDir().mkpath(otherFolder));
        bar->setProperty("currentPath", otherFolder);
        QTRY_VERIFY(views.activeViewId().isEmpty());
    }

    void testSavedViewReorderPreservesModifiedState()
    {
        ViewHarness h;
        SavedViewsStub views;
        views.rows << QVariantMap{{"view_id", "first"}, {"name", "First"},
            {"view_type", "list"}, {"scope", "all"}, {"query", QVariantMap{}},
            {"presentation", QVariantMap{}}, {"sort_order", 0}}
            << QVariantMap{{"view_id", "second"}, {"name", "Second"},
                {"view_type", "board"}, {"scope", "all"}, {"query", QVariantMap{}},
                {"presentation", QVariantMap{}}, {"sort_order", 1}};
        KnowledgeStub service;
        QueryModelStub query;
        QVERIFY(h.load(QStringLiteral("src/qml/knowledge/SavedViewsBar.qml"), "queryModel"));
        QQuickItem *bar = h.view.rootObject();
        bar->setProperty("viewsModel", QVariant::fromValue(static_cast<QObject *>(&views)));
        bar->setProperty("service", QVariant::fromValue(static_cast<QObject *>(&service)));
        bar->setProperty("queryModel", QVariant::fromValue(static_cast<QObject *>(&query)));
        views.setModified(true);

        QVERIFY(QMetaObject::invokeMethod(bar, "move", Q_ARG(QVariant, QVariant(0)),
            Q_ARG(QVariant, QVariant(1))));
        QCOMPARE(views.saveCalls, 2);
        QCOMPARE(views.saveClearModifiedFlags, QList<bool>({false, false}));
        QVERIFY(views.modified());
    }

    void testSavedViewsQmlPreservesRowsAndRefreshesInvalidations()
    {
        QFile bar(QStringLiteral(TEST_SOURCE_DIR "/src/qml/knowledge/SavedViewsBar.qml"));
        QVERIFY(bar.open(QIODevice::ReadOnly));
        const QString source = QString::fromUtf8(bar.readAll());
        QVERIFY(source.contains(QStringLiteral("viewsModel.view(row)")));
        QVERIFY(source.contains(QStringLiteral("onRowInvalidated")));
        QVERIFY(source.contains(QStringLiteral("root.queryModel.refresh()")));
        QVERIFY(source.contains(QStringLiteral("root.viewsModel.reload()")));
        QVERIFY(source.contains(QStringLiteral("shortcutMap[\"save_view\"] || \"Ctrl+Shift+S\"")));
        QVERIFY(source.contains(QStringLiteral("Keys.onShortcutOverride")));
        QVERIFY(source.contains(QStringLiteral("confirmDeleteSavedViewDialog")));
        QVERIFY(!source.contains(QStringLiteral("Alt+1")));
        QVERIFY(source.contains(QStringLiteral("root.revertActive()")));

        QFile editor(QStringLiteral(TEST_SOURCE_DIR "/src/qml/knowledge/KnowledgeQueryEditor.qml"));
        QVERIFY(editor.open(QIODevice::ReadOnly));
        const QString editorSource = QString::fromUtf8(editor.readAll());
        QVERIFY(editorSource.contains(QStringLiteral("function validate()")));
        QVERIFY(editorSource.contains(QStringLiteral("function buildQuery()")));
        QVERIFY(editorSource.contains(QStringLiteral("field: \"property\"")));
        QVERIFY(editorSource.contains(QStringLiteral("field: \"tag\"")));
        QVERIFY(editorSource.contains(QStringLiteral("field: \"rating\"")));
        QVERIFY(editorSource.contains(QStringLiteral("model: clauseRows")));
        QVERIFY(editorSource.contains(QStringLiteral("row.kind !== \"tag\"")));
        QVERIFY(!editorSource.contains(QStringLiteral("import QtQuick.Controls")));

        QVERIFY(!source.contains(QStringLiteral("import QtQuick.Controls")));

        QFile main(QStringLiteral(TEST_SOURCE_DIR "/src/qml/Main.qml"));
        QVERIFY(main.open(QIODevice::ReadOnly));
        const QString mainSource = QString::fromUtf8(main.readAll());
        QVERIFY(mainSource.contains(QStringLiteral("Knowledge.SavedViewsBar")));
        QVERIFY(mainSource.contains(QStringLiteral("viewsModel: typeof savedViews")));
        QVERIFY(mainSource.contains(QStringLiteral("queryModel: typeof knowledgeQuery")));
    }

    // ── Whole-branch review fixes ─────────────────────────────────────────
    // C1: a saved-view chip must actually switch the window, through the same
    // onViewActivated wiring the bar uses, and Ctrl+3 must return to files.
    void testSavedViewChipShowsListAndBoardInTheWindow()
    {
        App app;
        app.views.rows << QVariantMap{{"view_id", "list-view"}, {"name", "List"},
            {"view_type", "list"}, {"scope", "all"}, {"query", QVariantMap{}},
            {"presentation", QVariantMap{}}, {"sort_order", 0}}
            << QVariantMap{{"view_id", "folder-view"}, {"name", "Folder list"},
                {"view_type", "list"}, {"scope", "folder"}, {"query", QVariantMap{}},
                {"presentation", QVariantMap{{"scope", "folder"}, {"scopePath", QDir::homePath()}}},
                {"sort_order", 1}}
            << QVariantMap{{"view_id", "board-view"}, {"name", "Board"},
                {"view_type", "board"}, {"scope", "all"}, {"query", QVariantMap{}},
                {"presentation", QVariantMap{}}, {"sort_order", 2}};
        app.knowledge.definitions = {textDef("status", "Status", "enum", statusOptions())};
        app.query.setRows({taggedRow("/w/docs/a.txt", 1, 3), fileRow("/w/docs/b.txt")});
        QVERIFY(app.load());
        QTest::qWait(300);

        auto clickChip = [&](const QString &name) {
            QQuickItem *chip = app.item(name);
            QVERIFY2(chip, qPrintable(name));
            QVERIFY2(chip->isVisible(), qPrintable(name));
            QVERIFY2(chip->width() > 0 && chip->height() > 0, qPrintable(name));
            QTest::mouseClick(app.window, Qt::LeftButton, {},
                chip->mapToScene(QPointF(chip->width() / 2, chip->height() / 2)).toPoint());
        };
        auto inFiles = [&] {
            QTRY_VERIFY(!app.window->property("knowledgeViewActive").toBool());
            QQuickItem *view = app.activeSubView();
            QTRY_VERIFY(view && view->isVisible());
        };

        clickChip(QStringLiteral("savedViewChip_list-view"));
        QTRY_VERIFY(app.window->property("knowledgeViewActive").toBool());
        QTRY_VERIFY(shown(app.item("knowledgeListView")));
        QTRY_VERIFY(shown(app.item("knowledgeListRow:/w/docs/a.txt")));
        QTRY_VERIFY(inside(app.window->activeFocusItem(), app.item("knowledgeListView")));
        QTest::keyClick(app.window, Qt::Key_3, Qt::ControlModifier);
        inFiles();
        QTRY_VERIFY(!shown(app.item("knowledgeListView")));

        // A folder-scoped view leaves the list when the pane moves elsewhere.
        QVERIFY(QDir(app.home.path()).mkdir("elsewhere"));
        clickChip(QStringLiteral("savedViewChip_folder-view"));
        QTRY_VERIFY(app.window->property("knowledgeViewActive").toBool());
        QTRY_VERIFY(shown(app.item("knowledgeListView")));
        QVERIFY(QMetaObject::invokeMethod(app.window, "navigateActivePaneTo",
                                          Q_ARG(QVariant, app.home.filePath("elsewhere"))));
        QTRY_VERIFY(!app.window->property("knowledgeViewActive").toBool());
        QTRY_VERIFY(!shown(app.item("knowledgeListView")));
        QVERIFY(QMetaObject::invokeMethod(app.window, "navigateActivePaneTo",
                                          Q_ARG(QVariant, app.home.path())));

        // A board-type saved view covers the files without the list flag.
        clickChip(QStringLiteral("savedViewChip_board-view"));
        QTRY_COMPARE(app.query.m_viewType, QStringLiteral("board"));
        QTRY_VERIFY(shown(app.item("knowledgeBoardView")));
        QVERIFY(!app.window->property("knowledgeViewActive").toBool());
        QTest::keyClick(app.window, Qt::Key_3, Qt::ControlModifier);
        QTRY_COMPARE(app.query.m_viewType, QStringLiteral("list"));
        QTRY_VERIFY(!shown(app.item("knowledgeBoardView")));
        inFiles();
    }

    // C2: Delete on a focused tag chip removes the tag, never the file.
    void testTagChipDeleteDoesNotTrashTheSelection()
    {
        App app;
        app.useUndoProbe = true;
        app.initialFilePath = app.home.path();
        const QString path = app.home.filePath("tagged.txt");
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("tagged");
        file.close();
        app.knowledge.addTagTo(path, "urgent", 0);
        QVERIFY(app.load());
        QTRY_COMPARE(app.fileModel->rootPath(), app.home.path());
        const int row = app.rowForPath(path);
        QVERIFY(row >= 0);
        QQuickItem *view = app.activeSubView();
        QVERIFY(view);
        view->setProperty("selectedIndices", QVariantList{row});

        app.window->setProperty("inspectorWidth", 280);
        QTest::keyClick(app.window, Qt::Key_I, Qt::ControlModifier);
        QTRY_VERIFY(app.item("knowledgeFilePane"));
        QQuickItem *chip = nullptr;
        QTRY_VERIFY((chip = app.item("tagChip_urgent")));
        chip->forceActiveFocus();
        QTRY_VERIFY(chip->hasActiveFocus());

        QTest::keyClick(app.window, Qt::Key_Delete);
        QCOMPARE(app.undoProbe.trashCalls, 0);
        QTRY_COMPARE(app.knowledge.callCount("removeTag|"), 1);
        QVERIFY(app.knowledge.calls.last().endsWith(QStringLiteral("|urgent")));
        QVERIFY(QFileInfo::exists(path));
    }

    // C2: Space on a board card previews it; the window's quick-preview
    // shortcut must not swallow the key first.
    void testBoardSpacePreviewsInsteadOfBeingSwallowed()
    {
        App app;
        app.initialFilePath = app.home.path();
        const QString path = app.home.filePath("card.txt");
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("card");
        file.close();
        app.knowledge.definitions = {textDef("status", "Status", "enum", statusOptions())};
        app.query.setRows({fileRow(path, {{"status", "todo"}})});
        QVERIFY(app.load());
        QTRY_COMPARE(app.fileModel->rootPath(), app.home.path());
        QTest::qWait(200);

        QTest::keyClick(app.window, Qt::Key_4, Qt::ControlModifier);
        QTRY_VERIFY(shown(app.item("knowledgeBoardView")));
        QQuickItem *board = app.item("knowledgeBoardView");
        QTRY_COMPARE(board->property("focusedPath").toString(), path);
        board->forceActiveFocus();
        QTest::keyClick(app.window, Qt::Key_Space);
        QTRY_VERIFY(app.item("quickPreview"));
        QTRY_VERIFY(app.item("quickPreview")->property("active").toBool());
        QCOMPARE(app.item("quickPreview")->property("filePath").toString(), path);
    }

    // C2: Delete on a property row clears its value, never the file.
    void testPropertyRowDeleteDoesNotTrashTheSelection()
    {
        App app;
        app.useUndoProbe = true;
        app.initialFilePath = app.home.path();
        const QString path = app.home.filePath("notes.txt");
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("notes");
        file.close();
        app.knowledge.setValueOn(path, "notes", "draft");
        app.knowledge.definitions = {textDef("notes", "Notes", "text")};
        QVERIFY(app.load());
        QTRY_COMPARE(app.fileModel->rootPath(), app.home.path());
        const int row = app.rowForPath(path);
        QVERIFY(row >= 0);
        QQuickItem *view = app.activeSubView();
        QVERIFY(view);
        view->setProperty("selectedIndices", QVariantList{row});

        app.window->setProperty("inspectorWidth", 280);
        QTest::keyClick(app.window, Qt::Key_I, Qt::ControlModifier);
        QQuickItem *propertyRow = nullptr;
        QTRY_VERIFY((propertyRow = app.item("inspectorProperty_notes")));
        propertyRow->forceActiveFocus();
        QTRY_VERIFY(propertyRow->hasActiveFocus());
        QTest::keyClick(app.window, Qt::Key_Delete);
        QCOMPARE(app.undoProbe.trashCalls, 0);
        QTRY_VERIFY(app.knowledge.calls.contains(
            QStringLiteral("setValue|%1|notes|<clear>").arg(path)));
    }

    // I1: the coverage/status lines must have a real height (fontInfo existed
    // nowhere, so both lines rendered at height 0).
    void testCoverageAndStatusLinesHaveHeight()
    {
        auto datedRows = [](int n) {
            QList<QVariantMap> rows;
            for (int i = 0; i < n; ++i)
                rows << fileRow(QStringLiteral("/w/f%1.txt").arg(i, 3, 10, QLatin1Char('0')),
                                {{"status", i % 2 ? "todo" : "done"},
                                 {"due", QDate::currentDate().toString(Qt::ISODate)}});
            return rows;
        };
        {
            KView v;
            v.stub.definitions = {textDef("status", "Status", "enum", statusOptions()),
                                  textDef("due", "Due", "date")};
            QList<QVariantMap> rows = datedRows(450);
            v.query.setRows(rows.mid(0, 200));
            v.query.rest = rows.mid(200);
            QVERIFY(v.h.load("src/qml/knowledge/KnowledgeBoardView.qml", "harnessModel"));
            v.root = v.h.view.rootObject();
            v.root->setProperty("maxRows", 300);
            v.root->setProperty("service", QVariant::fromValue(static_cast<QObject *>(&v.stub)));
            v.root->setProperty("queryModel", QVariant::fromValue(static_cast<QObject *>(&v.query)));
            QTRY_VERIFY(v.h.item("boardCoverage")->isVisible());
            QVERIFY2(v.h.item("boardCoverage")->height() > 0,
                     qPrintable(QString::number(v.h.item("boardCoverage")->height())));
            v.root->setProperty("status", QStringLiteral("Status Todo applied to 2 files"));
            QTRY_VERIFY(v.h.item("boardStatus")->isVisible());
            QVERIFY(v.h.item("boardStatus")->height() > 0);
        }
        {
            KView v;
            v.stub.definitions = {textDef("status", "Status", "enum", statusOptions()),
                                  textDef("due", "Due", "date")};
            QList<QVariantMap> rows = datedRows(260);
            v.query.setRows(rows.mid(0, 200));
            v.query.rest = rows.mid(200);
            QVERIFY(v.h.load("src/qml/knowledge/KnowledgeCalendarView.qml", "harnessModel"));
            v.root = v.h.view.rootObject();
            v.root->setProperty("maxRows", 100);
            v.root->setProperty("service", QVariant::fromValue(static_cast<QObject *>(&v.stub)));
            v.root->setProperty("queryModel", QVariant::fromValue(static_cast<QObject *>(&v.query)));
            QTRY_VERIFY(v.h.item("calendarCoverage")->isVisible());
            QVERIFY2(v.h.item("calendarCoverage")->height() > 0,
                     qPrintable(QString::number(v.h.item("calendarCoverage")->height())));
            v.root->setProperty("status", QStringLiteral("Due applied to 3 files"));
            QTRY_VERIFY(v.h.item("calendarStatus")->isVisible());
            QVERIFY(v.h.item("calendarStatus")->height() > 0);
        }
    }

    // I2: completing an in-app rename relinks the knowledge row.
    void testInAppRenameRelinksKnowledge()
    {
        App app;
        app.initialFilePath = app.home.path();
        const QString oldPath = app.home.filePath("old-name.txt");
        QFile file(oldPath);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("rename me");
        file.close();
        QVERIFY(app.load());
        QTRY_COMPARE(app.fileModel->rootPath(), app.home.path());

        QVERIFY(QMetaObject::invokeMethod(app.window, "openRenameDialogForPath",
                                          Q_ARG(QVariant, oldPath)));
        QQuickItem *dialog = nullptr;
        QTRY_VERIFY((dialog = app.item("renameDialog")));
        QObject *field = dialog->property("field").value<QObject *>();
        QVERIFY(field);
        field->setProperty("text", QStringLiteral("new-name.txt"));
        QVERIFY(QMetaObject::invokeMethod(dialog, "accept"));
        const QString newPath = app.home.filePath("new-name.txt");
        QTRY_VERIFY(QFileInfo::exists(newPath));
        QTRY_VERIFY(app.knowledge.relinkCalls.contains(oldPath + "|" + newPath));
    }

    // I3: with the page editor as an overlay, Delete must not act on the
    // hidden file selection.
    void testPageEditorOverlayHidesTheFileSelectionFromDelete()
    {
        App app;
        app.useUndoProbe = true;
        app.initialFilePath = app.home.path();
        const QString path = app.home.filePath("hidden-selection.txt");
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("still here");
        file.close();
        QVERIFY(app.load());
        QTRY_COMPARE(app.fileModel->rootPath(), app.home.path());
        const int row = app.rowForPath(path);
        QVERIFY(row >= 0);
        QQuickItem *view = app.activeSubView();
        QVERIFY(view);
        view->setProperty("selectedIndices", QVariantList{row});
        QVariant selected;
        QVERIFY(QMetaObject::invokeMethod(app.window, "getSelectedPaths",
            Q_RETURN_ARG(QVariant, selected), Q_ARG(QVariant, QStringLiteral("primary"))));
        QCOMPARE(selected.toStringList(), QStringList{path});

        QVERIFY(QMetaObject::invokeMethod(app.window, "openPageEditor",
                                          Q_ARG(QVariant, path)));
        QTRY_VERIFY(app.window->property("pageEditorOpen").toBool());
        QTRY_VERIFY(app.window->property("pageEditorOverlay").toBool());
        QVERIFY(QMetaObject::invokeMethod(app.window, "getSelectedPaths",
            Q_RETURN_ARG(QVariant, selected), Q_ARG(QVariant, QStringLiteral("primary"))));
        QVERIFY(selected.toStringList().isEmpty());
        QQuickItem *page = app.item("pageEditor");
        QVERIFY(page);
        page->forceActiveFocus();
        QTest::keyClick(app.window, Qt::Key_Delete);
        QTest::qWait(100);
        QCOMPARE(app.undoProbe.trashCalls, 0);
        QVERIFY(QFileInfo::exists(path));
    }

    // I4: Return on a folder row navigates instead of opening the folder as
    // a file.
    void testFolderCardReturnNavigatesThroughTheWindow()
    {
        App app;
        app.initialFilePath = app.home.path();
        QVERIFY(QDir(app.home.path()).mkdir("sub"));
        const QString sub = app.home.filePath("sub");
        app.query.setRows({fileRow(sub, {}, "inode/directory", true)});
        QVERIFY(app.load());
        QTRY_COMPARE(app.fileModel->rootPath(), app.home.path());
        QVERIFY(QMetaObject::invokeMethod(app.window, "activateKnowledgeListView"));
        QTRY_VERIFY(shown(app.item("knowledgeListView")));
        QTRY_VERIFY(inside(app.window->activeFocusItem(), app.item("knowledgeListView")));
        QTest::keyClick(app.window, Qt::Key_Return);
        QTRY_COMPARE(QFileInfo(app.fileModel->rootPath()).canonicalFilePath(),
                     QFileInfo(sub).canonicalFilePath());
        QVERIFY(app.window->property("runCandidatePath").toString().isEmpty());
    }

    // I5: applying a property filter from the file view shows the result as
    // the knowledge list instead of silently changing a hidden model.
    void testFilterApplyFromFileViewShowsTheKnowledgeList()
    {
        App app;
        app.initialFilePath = app.home.path();
        app.knowledge.definitions = {textDef("status", "Status", "enum", statusOptions())};
        app.query.setRows({taggedRow("/w/docs/a.txt", 1, 3)});
        QVERIFY(app.load());
        QTRY_COMPARE(app.fileModel->rootPath(), app.home.path());
        QTest::qWait(200);

        QVERIFY(QMetaObject::invokeMethod(app.window, "openSearch"));
        QQuickItem *panel = nullptr;
        QTRY_VERIFY((panel = app.item("filterPanel")));
        QTRY_VERIFY(panel->property("propertyDefinitions").toList().size() >= 1);
        panel->setProperty("propertyKey", QStringLiteral("status"));
        panel->setProperty("propertyOperator", QStringLiteral("eq"));
        panel->setProperty("propertyValue", QStringLiteral("todo"));
        QVERIFY(QMetaObject::invokeMethod(panel, "applyPropertyFilter"));
        QTRY_VERIFY(app.window->property("knowledgeViewActive").toBool());
        QTRY_VERIFY(shown(app.item("knowledgeListView")));
        QTRY_VERIFY(shown(app.item("knowledgeListRow:/w/docs/a.txt")));
    }

    // I6: Ctrl+I / Ctrl+Shift+P inside a board act on the focused card, not
    // the pane folder.
    void testBoardFocusedPathIsTheInspectorAndPageTarget()
    {
        App app;
        app.initialFilePath = app.home.path();
        const QString path = app.home.filePath("focused-card.txt");
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("focused");
        file.close();
        app.knowledge.definitions = {textDef("status", "Status", "enum", statusOptions())};
        app.query.setRows({fileRow(path, {{"status", "todo"}})});
        QVERIFY(app.load());
        QTRY_COMPARE(app.fileModel->rootPath(), app.home.path());
        QTest::qWait(200);

        QTest::keyClick(app.window, Qt::Key_4, Qt::ControlModifier);
        QTRY_VERIFY(shown(app.item("knowledgeBoardView")));
        QQuickItem *board = app.item("knowledgeBoardView");
        board->setProperty("focusedPath", path);
        QCOMPARE(board->property("focusedPath").toString(), path);

        QVariant result;
        QVERIFY(QMetaObject::invokeMethod(app.window, "inspectorSelectionPaths",
                                          Q_RETURN_ARG(QVariant, result)));
        QCOMPARE(result.toStringList(), QStringList{path});
        QVERIFY(QMetaObject::invokeMethod(app.window, "pageTargetPath",
                                          Q_RETURN_ARG(QVariant, result)));
        QCOMPARE(result.toString(), path);

        QTest::keyClick(app.window, Qt::Key_I, Qt::ControlModifier);
        QTRY_VERIFY(app.window->property("inspectorOpen").toBool());
        QQuickItem *pane = nullptr;
        QTRY_VERIFY((pane = app.item("knowledgeFilePane")));
        QTRY_VERIFY(pane->property("paths").toList().contains(path));
    }

    // Re-review 1/4: an inspector overlay must still describe the selected
    // file (not fall through to the pane folder), while destructive shortcuts
    // stay gated, and the selection status follows the overlay open/close.
    void testInspectorOverlayKeepsTheSelectedFile()
    {
        App app;
        app.useUndoProbe = true;
        app.initialFilePath = app.home.path();
        const QString path = app.home.filePath("overlay-selected.txt");
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("selected");
        file.close();
        app.knowledge.addTagTo(path, "shown", 0);
        QVERIFY(app.load());
        QTRY_COMPARE(app.fileModel->rootPath(), app.home.path());
        const int row = app.rowForPath(path);
        QVERIFY(row >= 0);
        QQuickItem *view = app.activeSubView();
        QVERIFY(view);
        view->setProperty("selectedIndices", QVariantList{row});
        QVERIFY(QMetaObject::invokeMethod(app.window, "updateSelectionStatus"));
        QCOMPARE(app.window->property("currentSelectedCount").toInt(), 1);

        app.window->setProperty("inspectorLayoutOverride", QStringLiteral("overlay"));
        app.window->setProperty("inspectorWidth", 280);
        QTest::keyClick(app.window, Qt::Key_I, Qt::ControlModifier);
        QTRY_VERIFY(app.window->property("inspectorOverlay").toBool());
        QQuickItem *pane = nullptr;
        QTRY_VERIFY((pane = app.item("knowledgeFilePane")));
        QTRY_VERIFY(pane->property("paths").toList().contains(path));
        QVERIFY(!pane->property("paths").toList().contains(QDir::homePath()));
        QTRY_VERIFY(app.item("tagChip_shown"));
        // The destructive gate stays on: the selection is hidden.
        QCOMPARE(app.window->property("currentSelectedCount").toInt(), 0);
        QVariant selected;
        QVERIFY(QMetaObject::invokeMethod(app.window, "getSelectedPaths",
            Q_RETURN_ARG(QVariant, selected), Q_ARG(QVariant, QStringLiteral("primary"))));
        QVERIFY(selected.toStringList().isEmpty());
        QTest::keyClick(app.window, Qt::Key_Delete);
        QTest::qWait(100);
        QCOMPARE(app.undoProbe.trashCalls, 0);
        QVERIFY(QFileInfo::exists(path));

        // Closing the overlay restores the status of the still-made selection.
        QTest::keyClick(app.window, Qt::Key_I, Qt::ControlModifier);
        QTRY_VERIFY(!app.window->property("inspectorOpen").toBool());
        QTRY_COMPARE(app.window->property("currentSelectedCount").toInt(), 1);
    }

    // Re-review 2: a filter-activated list is folder-scoped; navigating to
    // another folder retires it instead of showing folder A's rows over B.
    void testFilterListIsRetiredAfterFolderNavigation()
    {
        App app;
        app.initialFilePath = app.home.path();
        QVERIFY(QDir(app.home.path()).mkdir("folder-b"));
        app.knowledge.definitions = {textDef("status", "Status", "enum", statusOptions())};
        app.query.setRows({taggedRow("/w/docs/a.txt", 1, 3)});
        QVERIFY(app.load());
        QTRY_COMPARE(app.fileModel->rootPath(), app.home.path());
        QTest::qWait(200);

        QVERIFY(QMetaObject::invokeMethod(app.window, "openSearch"));
        QQuickItem *panel = nullptr;
        QTRY_VERIFY((panel = app.item("filterPanel")));
        QTRY_VERIFY(panel->property("propertyDefinitions").toList().size() >= 1);
        panel->setProperty("propertyKey", QStringLiteral("status"));
        panel->setProperty("propertyOperator", QStringLiteral("eq"));
        panel->setProperty("propertyValue", QStringLiteral("todo"));
        QVERIFY(QMetaObject::invokeMethod(panel, "applyPropertyFilter"));
        QTRY_VERIFY(app.window->property("knowledgeViewActive").toBool());
        QTRY_VERIFY(shown(app.item("knowledgeListView")));
        QVERIFY(app.window->property("knowledgeFolderScoped").toBool());

        QVERIFY(QMetaObject::invokeMethod(app.window, "navigateActivePaneTo",
                                          Q_ARG(QVariant, app.home.filePath("folder-b"))));
        QTRY_VERIFY(!app.window->property("knowledgeViewActive").toBool());
        QTRY_VERIFY(!shown(app.item("knowledgeListView")));
        QQuickItem *filesView = app.activeSubView();
        QTRY_VERIFY(filesView && filesView->isVisible());
    }
};

QTEST_MAIN(TestKnowledgeViews)
#include "tst_knowledgeviews.moc"

// Developer-only benchmark fixture for the knowledge layer.
//
// Not registered with CTest and not part of the default build: timing is
// machine-dependent, so it prints numbers for a human instead of asserting.
// See docs/knowledge-layer.md for the recorded 10k/100k run.
//
// Usage: knowledge-benchmark [row-count]   (default 10000)
//
// Seeds a throwaway KnowledgeStore database inside a batch transaction with
// synthetic files, eight tag colours, typed property values (text, number,
// date, enum), pages and a few saved views, then measures the store's query
// path (count + page materialisation) twenty times per query and prints the
// median. EXPLAIN QUERY PLAN output for the same shapes makes index use
// visible. Memory is the process's VmHWM from /proc/self/status.

#include "services/knowledgestore.h"

#include <QCoreApplication>
#include <QDate>
#include <QDateTime>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QSqlRecord>
#include <QTemporaryDir>
#include <QTextStream>
#include <QVector>

#include <algorithm>
#include <cstdio>

namespace {

constexpr int kTimingRepeats = 20;
constexpr int kPageSize = 50;
constexpr int kTagCount = 8;

QTextStream &out()
{
    static QTextStream stream(stdout);
    return stream;
}

void fail(const QString &message)
{
    out() << "knowledge-benchmark: " << message << '\n';
    out().flush();
    std::exit(1);
}

QVariantMap clause(const QString &field, const QString &op, const QVariant &value = QVariant())
{
    QVariantMap node = {{QStringLiteral("field"), field}, {QStringLiteral("op"), op}};
    if (value.isValid())
        node.insert(QStringLiteral("value"), value);
    return node;
}

QVariantMap propertyClause(const QString &key, const QString &op, const QVariant &value)
{
    return {{QStringLiteral("field"), QStringLiteral("property")},
            {QStringLiteral("key"), key},
            {QStringLiteral("op"), op},
            {QStringLiteral("value"), value}};
}

QVariantMap allOf(const QVariantList &children)
{
    return {{QStringLiteral("version"), 1}, {QStringLiteral("all"), children}};
}

double median(QVector<double> samples)
{
    if (samples.isEmpty())
        return 0.0;
    std::sort(samples.begin(), samples.end());
    const int middle = samples.size() / 2;
    if (samples.size() % 2 == 1)
        return samples.at(middle);
    return (samples.at(middle - 1) + samples.at(middle)) / 2.0;
}

qint64 statusValueKb(const char *key)
{
    QFile status(QStringLiteral("/proc/self/status"));
    if (!status.open(QIODevice::ReadOnly))
        return -1;
    // procfs files report size 0, so QFile::atEnd() would short-circuit before
    // reading; read the whole (small) file instead.
    const QByteArray contents = status.readAll();
    for (const QByteArray &rawLine : contents.split('\n')) {
        const QString line = QString::fromUtf8(rawLine);
        if (!line.startsWith(QLatin1String(key)))
            continue;
        const QStringList parts = line.split(QLatin1Char(':'));
        if (parts.size() < 2)
            return -1;
        bool ok = false;
        const qint64 value = parts.at(1).trimmed().split(QLatin1Char(' '), Qt::SkipEmptyParts)
                                 .value(0)
                                 .toLongLong(&ok);
        return ok ? value : -1;
    }
    return -1;
}

QString formatKb(qint64 kb)
{
    if (kb < 0)
        return QStringLiteral("n/a");
    return QStringLiteral("%1 KiB (%2 MiB)")
        .arg(kb)
        .arg(QString::number(kb / 1024.0, 'f', 1));
}

struct QueryMeasurement
{
    QString label;
    double medianMs = 0.0;
    double minMs = 0.0;
    double maxMs = 0.0;
    int total = 0;
    int rows = 0;
    QString error;
};

QueryMeasurement measure(KnowledgeStore &store, const QString &label, const QVariantMap &ast,
                         int limit, int offset)
{
    QueryMeasurement measurement;
    measurement.label = label;

    // Two warm-up runs so the first page fault / prepared-statement cache does
    // not dominate the median.
    for (int i = 0; i < 2; ++i) {
        QString error;
        const QVariantMap result = store.query(ast, limit, offset, &error);
        if (!error.isEmpty()) {
            measurement.error = error;
            return measurement;
        }
        measurement.total = result.value(QStringLiteral("total")).toInt();
        measurement.rows = result.value(QStringLiteral("rows")).toList().size();
    }

    QVector<double> samples;
    samples.reserve(kTimingRepeats);
    for (int i = 0; i < kTimingRepeats; ++i) {
        QElapsedTimer timer;
        timer.start();
        QString error;
        const QVariantMap result = store.query(ast, limit, offset, &error);
        samples.append(timer.nsecsElapsed() / 1'000'000.0);
        if (!error.isEmpty()) {
            measurement.error = error;
            return measurement;
        }
        measurement.total = result.value(QStringLiteral("total")).toInt();
        measurement.rows = result.value(QStringLiteral("rows")).toList().size();
    }

    measurement.medianMs = median(samples);
    measurement.minMs = *std::min_element(samples.cbegin(), samples.cend());
    measurement.maxMs = *std::max_element(samples.cbegin(), samples.cend());
    return measurement;
}

bool insertSeedRows(QSqlDatabase &db, int rowCount, QString *error)
{
    QSqlQuery fileInsert(db);
    if (!fileInsert.prepare(QStringLiteral(
            "INSERT INTO files (file_id, path_key, path, size_bytes, mtime_ms, mime_type, "
            "rating, created_ms, updated_ms) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?)"))) {
        *error = fileInsert.lastError().text();
        return false;
    }

    QSqlQuery tagInsert(db);
    if (!tagInsert.prepare(QStringLiteral(
            "INSERT INTO tags (tag_id, name, name_key, color_slot, created_ms) "
            "VALUES (?, ?, ?, ?, ?)"))) {
        *error = tagInsert.lastError().text();
        return false;
    }

    QSqlQuery fileTagInsert(db);
    if (!fileTagInsert.prepare(QStringLiteral(
            "INSERT INTO file_tags (file_id, tag_id, created_ms) VALUES (?, ?, ?)"))) {
        *error = fileTagInsert.lastError().text();
        return false;
    }

    QSqlQuery valueInsert(db);
    if (!valueInsert.prepare(QStringLiteral(
            "INSERT INTO file_values (file_id, property_id, value_text, value_number, "
            "value_boolean, value_date, updated_ms) VALUES (?, ?, ?, ?, ?, ?, ?)"))) {
        *error = valueInsert.lastError().text();
        return false;
    }

    QSqlQuery pageInsert(db);
    if (!pageInsert.prepare(QStringLiteral(
            "INSERT INTO pages (page_id, file_id, title, body_markdown, sort_order, "
            "created_ms, updated_ms) VALUES (?, ?, ?, ?, ?, ?, ?)"))) {
        *error = pageInsert.lastError().text();
        return false;
    }

    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    const QDate dateBase(2025, 1, 1);

    // Eight tag definitions, one per colour slot, shared by every file.
    for (int slot = 0; slot < kTagCount; ++slot) {
        tagInsert.addBindValue(QStringLiteral("tag-%1").arg(slot));
        tagInsert.addBindValue(QStringLiteral("bench-tag-%1").arg(slot));
        tagInsert.addBindValue(QStringLiteral("bench-tag-%1").arg(slot));
        tagInsert.addBindValue(slot);
        tagInsert.addBindValue(now);
        if (!tagInsert.exec()) {
            *error = tagInsert.lastError().text();
            return false;
        }
    }

    for (int i = 0; i < rowCount; ++i) {
        const QString fileId = QStringLiteral("file-%1").arg(i, 8, 10, QLatin1Char('0'));
        const QString path = QStringLiteral("/bench/knowledge/file-%1.md")
                                 .arg(i, 8, 10, QLatin1Char('0'));
        const qint64 mtime = now - static_cast<qint64>(i) * 60'000;

        fileInsert.addBindValue(fileId);
        fileInsert.addBindValue(path);
        fileInsert.addBindValue(path);
        fileInsert.addBindValue(1024 + (i % 4096));
        fileInsert.addBindValue(mtime);
        fileInsert.addBindValue(QStringLiteral("text/markdown"));
        fileInsert.addBindValue(i % 6);
        fileInsert.addBindValue(now);
        fileInsert.addBindValue(now);
        if (!fileInsert.exec()) {
            *error = fileInsert.lastError().text();
            return false;
        }

        // Two tags per file, spread across all eight colour slots.
        const int firstTag = i % kTagCount;
        const int secondTag = (i * 5 + 3) % kTagCount;
        const int tags[2] = {firstTag, secondTag};
        for (int t = 0; t < 2; ++t) {
            if (t == 1 && tags[1] == tags[0])
                continue;
            fileTagInsert.addBindValue(fileId);
            fileTagInsert.addBindValue(QStringLiteral("tag-%1").arg(tags[t]));
            fileTagInsert.addBindValue(now);
            if (!fileTagInsert.exec()) {
                *error = fileTagInsert.lastError().text();
                return false;
            }
        }

        // Four typed property values per file: text, number, date, enum.
        static const char *const categories[] = {"alpha", "beta", "gamma"};
        valueInsert.addBindValue(fileId);
        valueInsert.addBindValue(QStringLiteral("prop-text"));
        valueInsert.addBindValue(QString::fromLatin1(categories[i % 3]));
        valueInsert.addBindValue(QVariant());
        valueInsert.addBindValue(QVariant());
        valueInsert.addBindValue(QVariant());
        valueInsert.addBindValue(now);
        if (!valueInsert.exec()) {
            *error = valueInsert.lastError().text();
            return false;
        }

        valueInsert.addBindValue(fileId);
        valueInsert.addBindValue(QStringLiteral("prop-number"));
        valueInsert.addBindValue(QVariant());
        valueInsert.addBindValue(i % 1000);
        valueInsert.addBindValue(QVariant());
        valueInsert.addBindValue(QVariant());
        valueInsert.addBindValue(now);
        if (!valueInsert.exec()) {
            *error = valueInsert.lastError().text();
            return false;
        }

        valueInsert.addBindValue(fileId);
        valueInsert.addBindValue(QStringLiteral("prop-date"));
        valueInsert.addBindValue(QVariant());
        valueInsert.addBindValue(QVariant());
        valueInsert.addBindValue(QVariant());
        valueInsert.addBindValue(dateBase.addDays(i % 730).toString(Qt::ISODate));
        valueInsert.addBindValue(now);
        if (!valueInsert.exec()) {
            *error = valueInsert.lastError().text();
            return false;
        }

        static const char *const statuses[] = {"todo", "doing", "done"};
        valueInsert.addBindValue(fileId);
        valueInsert.addBindValue(QStringLiteral("prop-enum"));
        valueInsert.addBindValue(QString::fromLatin1(statuses[i % 3]));
        valueInsert.addBindValue(QVariant());
        valueInsert.addBindValue(QVariant());
        valueInsert.addBindValue(QVariant());
        valueInsert.addBindValue(now);
        if (!valueInsert.exec()) {
            *error = valueInsert.lastError().text();
            return false;
        }

        // Every tenth file carries a Page so page counts are non-trivial.
        if (i % 10 == 0) {
            pageInsert.addBindValue(fileId);
            pageInsert.addBindValue(fileId);
            pageInsert.addBindValue(QStringLiteral("Note %1").arg(i));
            pageInsert.addBindValue(QStringLiteral("# Benchmark note\n\nSynthetic page body."));
            pageInsert.addBindValue(0);
            pageInsert.addBindValue(now);
            pageInsert.addBindValue(now);
            if (!pageInsert.exec()) {
                *error = pageInsert.lastError().text();
                return false;
            }
        }
    }

    return true;
}

bool seedDatabase(KnowledgeStore &store, int rowCount, QString *error)
{
    if (!store.isOpen()) {
        *error = QStringLiteral("knowledge database did not open");
        return false;
    }

    QSqlDatabase db = QSqlDatabase::database(store.connectionName());
    if (!db.isOpen()) {
        *error = QStringLiteral("knowledge connection is not open");
        return false;
    }

    if (!db.transaction()) {
        *error = db.lastError().text();
        return false;
    }

    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    const QVariantList definitions = {
        QVariantMap({{QStringLiteral("property_id"), QStringLiteral("prop-text")},
                     {QStringLiteral("key"), QStringLiteral("category")},
                     {QStringLiteral("label"), QStringLiteral("Category")},
                     {QStringLiteral("value_type"), QStringLiteral("text")},
                     {QStringLiteral("options_json"), QStringLiteral("[]")}}),
        QVariantMap({{QStringLiteral("property_id"), QStringLiteral("prop-number")},
                     {QStringLiteral("key"), QStringLiteral("score")},
                     {QStringLiteral("label"), QStringLiteral("Score")},
                     {QStringLiteral("value_type"), QStringLiteral("number")},
                     {QStringLiteral("options_json"), QStringLiteral("[]")}}),
        QVariantMap({{QStringLiteral("property_id"), QStringLiteral("prop-date")},
                     {QStringLiteral("key"), QStringLiteral("due")},
                     {QStringLiteral("label"), QStringLiteral("Due")},
                     {QStringLiteral("value_type"), QStringLiteral("date")},
                     {QStringLiteral("options_json"), QStringLiteral("[]")}}),
        QVariantMap(
            {{QStringLiteral("property_id"), QStringLiteral("prop-enum")},
             {QStringLiteral("key"), QStringLiteral("status")},
             {QStringLiteral("label"), QStringLiteral("Status")},
             {QStringLiteral("value_type"), QStringLiteral("enum")},
             {QStringLiteral("options_json"),
              QStringLiteral("[{\"value\":\"todo\",\"label\":\"Todo\",\"slot\":0},"
                             "{\"value\":\"doing\",\"label\":\"Doing\",\"slot\":1},"
                             "{\"value\":\"done\",\"label\":\"Done\",\"slot\":2}]")}}),
    };

    QSqlQuery definitionInsert(db);
    if (!definitionInsert.prepare(QStringLiteral(
            "INSERT INTO property_definitions (property_id, key, label, value_type, "
            "options_json, scope_key, searchable, created_ms, updated_ms) "
            "VALUES (?, ?, ?, ?, ?, '', 1, ?, ?)"))) {
        *error = definitionInsert.lastError().text();
        db.rollback();
        return false;
    }
    for (const QVariant &raw : definitions) {
        const QVariantMap definition = raw.toMap();
        definitionInsert.addBindValue(definition.value(QStringLiteral("property_id")));
        definitionInsert.addBindValue(definition.value(QStringLiteral("key")));
        definitionInsert.addBindValue(definition.value(QStringLiteral("label")));
        definitionInsert.addBindValue(definition.value(QStringLiteral("value_type")));
        definitionInsert.addBindValue(definition.value(QStringLiteral("options_json")));
        definitionInsert.addBindValue(now);
        definitionInsert.addBindValue(now);
        if (!definitionInsert.exec()) {
            *error = definitionInsert.lastError().text();
            db.rollback();
            return false;
        }
    }

    if (!insertSeedRows(db, rowCount, error)) {
        db.rollback();
        return false;
    }

    if (!db.commit()) {
        *error = db.lastError().text();
        db.rollback();
        return false;
    }
    return true;
}

bool seedSavedViews(KnowledgeStore &store, QString *error)
{
    const QVariantList views = {
        QVariantMap({{QStringLiteral("name"), QStringLiteral("All files")},
                     {QStringLiteral("view_type"), QStringLiteral("list")},
                     {QStringLiteral("query"), QVariantMap()},
                     {QStringLiteral("sort_order"), 0}}),
        QVariantMap({{QStringLiteral("name"), QStringLiteral("Bench tag")},
                     {QStringLiteral("view_type"), QStringLiteral("board")},
                     {QStringLiteral("query"),
                      allOf({clause(QStringLiteral("tag"), QStringLiteral("has"),
                                    QStringLiteral("bench-tag-3"))})},
                     {QStringLiteral("sort_order"), 1}}),
        QVariantMap({{QStringLiteral("name"), QStringLiteral("Due soon")},
                     {QStringLiteral("view_type"), QStringLiteral("calendar")},
                     {QStringLiteral("query"),
                      allOf({propertyClause(QStringLiteral("due"), QStringLiteral("after"),
                                            QStringLiteral("2025-06-01")),
                             propertyClause(QStringLiteral("due"), QStringLiteral("before"),
                                            QStringLiteral("2025-12-31"))})},
                     {QStringLiteral("sort_order"), 2}}),
    };
    for (const QVariant &raw : views) {
        if (!store.saveView(raw.toMap(), error))
            return false;
    }
    return true;
}

void printPlan(QSqlDatabase &db, const QString &label, const QString &sql,
               const QVariantList &binds)
{
    out() << "  " << label << '\n';
    QSqlQuery query(db);
    if (!query.prepare(QStringLiteral("EXPLAIN QUERY PLAN ") + sql)) {
        out() << "    ! prepare failed: " << query.lastError().text() << '\n';
        return;
    }
    for (const QVariant &bind : binds)
        query.addBindValue(bind);
    if (!query.exec()) {
        out() << "    ! explain failed: " << query.lastError().text() << '\n';
        return;
    }
    bool any = false;
    while (query.next()) {
        // SQLite's EXPLAIN QUERY PLAN detail column is the last one.
        out() << "    " << query.value(query.record().count() - 1).toString() << '\n';
        any = true;
    }
    if (!any)
        out() << "    (no plan rows)\n";
}

void printUsage()
{
    out() << "usage: knowledge-benchmark [row-count]   (default 10000)\n";
    out().flush();
}

} // namespace

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    QCoreApplication::setApplicationName(QStringLiteral("hyprfm"));

    if (!QSqlDatabase::isDriverAvailable(QStringLiteral("QSQLITE")))
        fail(QStringLiteral("the QSQLITE driver is not available"));

    int rowCount = 10000;
    if (argc > 1) {
        bool ok = false;
        rowCount = QString::fromLocal8Bit(argv[1]).toInt(&ok);
        if (!ok || rowCount <= 0) {
            printUsage();
            return 2;
        }
    }

    QTemporaryDir dir;
    if (!dir.isValid())
        fail(QStringLiteral("could not create a temporary directory"));
    const QString dbPath = dir.filePath(QStringLiteral("knowledge.sqlite"));

    KnowledgeStore store(dbPath);
    QString error;
    QElapsedTimer seedTimer;
    seedTimer.start();
    if (!store.open(&error))
        fail(QStringLiteral("could not open the knowledge database: %1").arg(error));
    if (!seedDatabase(store, rowCount, &error))
        fail(QStringLiteral("could not seed %1 rows: %2").arg(rowCount).arg(error));
    if (!seedSavedViews(store, &error))
        fail(QStringLiteral("could not seed saved views: %1").arg(error));
    const double seedMs = seedTimer.nsecsElapsed() / 1'000'000.0;

    out() << "knowledge-benchmark\n";
    out() << "rows: " << rowCount << "   page size: " << kPageSize
          << "   repeats: " << kTimingRepeats << '\n';
    out() << "database: " << dbPath << "   size: "
          << QString::number(QFileInfo(dbPath).size() / (1024.0 * 1024.0), 'f', 2) << " MiB\n";
    out() << "seed wall time: " << QString::number(seedMs, 'f', 1) << " ms\n\n";
    out().flush();

    const QVariantMap fullQuery;
    const QVariantMap tagQuery = allOf({clause(QStringLiteral("tag"), QStringLiteral("has"),
                                               QStringLiteral("bench-tag-3"))});
    const QVariantMap propertyEqQuery =
        allOf({propertyClause(QStringLiteral("category"), QStringLiteral("eq"),
                              QStringLiteral("beta"))});
    const QVariantMap dateRangeQuery =
        allOf({propertyClause(QStringLiteral("due"), QStringLiteral("after"),
                              QStringLiteral("2025-06-01")),
               propertyClause(QStringLiteral("due"), QStringLiteral("before"),
                              QStringLiteral("2025-12-31"))});

    const QVector<QueryMeasurement> measurements = {
        measure(store, QStringLiteral("full query, page 1"), fullQuery, kPageSize, 0),
        measure(store, QStringLiteral("full query, page 10"), fullQuery, kPageSize,
                kPageSize * 9),
        measure(store, QStringLiteral("tag has (bench-tag-3)"), tagQuery, kPageSize, 0),
        measure(store, QStringLiteral("property eq (category = beta)"), propertyEqQuery,
                kPageSize, 0),
        measure(store, QStringLiteral("property date range (2025-06-01..2025-12-31)"),
                dateRangeQuery, kPageSize, 0),
    };

    out() << "query                                            median       min       max    rows"
             "    total\n";
    out() << "--------------------------------------------------------------------------------"
             "-----------\n";
    for (const QueryMeasurement &measurement : measurements) {
        if (!measurement.error.isEmpty())
            fail(QStringLiteral("query '%1' failed: %2").arg(measurement.label,
                                                             measurement.error));
        out() << measurement.label.leftJustified(48, QLatin1Char(' ')) << " "
              << QString::number(measurement.medianMs, 'f', 3).rightJustified(8)
              << "  " << QString::number(measurement.minMs, 'f', 3).rightJustified(8)
              << "  " << QString::number(measurement.maxMs, 'f', 3).rightJustified(8)
              << "  " << QString::number(measurement.rows).rightJustified(6)
              << "  " << QString::number(measurement.total).rightJustified(8) << '\n';
    }
    out() << '\n';

    QSqlDatabase db = QSqlDatabase::database(store.connectionName());
    const QString rowsSelect = QStringLiteral(
        "SELECT file_id, path, path_key, rating, missing_since_ms, mime_type, size_bytes, "
        "mtime_ms FROM files WHERE %1 ORDER BY path_key ASC LIMIT ? OFFSET ?");

    out() << "EXPLAIN QUERY PLAN\n";
    printPlan(db, QStringLiteral("full query (count)"),
              QStringLiteral("SELECT COUNT(*) FROM files WHERE 1"), {});
    printPlan(db, QStringLiteral("full query (rows)"),
              rowsSelect.arg(QStringLiteral("1")), {kPageSize, 0});
    printPlan(db, QStringLiteral("tag has (count)"),
              QStringLiteral("SELECT COUNT(*) FROM files WHERE EXISTS (SELECT 1 FROM file_tags ft "
                             "JOIN tags t ON t.tag_id = ft.tag_id WHERE ft.file_id = files.file_id "
                             "AND t.name_key IN (?))"),
              {QStringLiteral("bench-tag-3")});
    printPlan(db, QStringLiteral("property eq (count)"),
              QStringLiteral("SELECT COUNT(*) FROM files WHERE EXISTS (SELECT 1 FROM file_values v "
                             "WHERE v.file_id = files.file_id AND v.property_id = ? "
                             "AND v.value_text = ?)"),
              {QStringLiteral("prop-text"), QStringLiteral("beta")});
    printPlan(db, QStringLiteral("property date range (count)"),
              QStringLiteral("SELECT COUNT(*) FROM files WHERE "
                             "EXISTS (SELECT 1 FROM file_values v WHERE v.file_id = files.file_id "
                             "AND v.property_id = ? AND v.value_date > ?) AND "
                             "EXISTS (SELECT 1 FROM file_values v WHERE v.file_id = files.file_id "
                             "AND v.property_id = ? AND v.value_date < ?)"),
              {QStringLiteral("prop-date"), QStringLiteral("2025-06-01"),
               QStringLiteral("prop-date"), QStringLiteral("2025-12-31")});
    out() << '\n';

    out() << "peak RSS (VmHWM): " << formatKb(statusValueKb("VmHWM:")) << '\n';
    out() << "current RSS (VmRSS): " << formatKb(statusValueKb("VmRSS:")) << '\n';
    out().flush();

    store.close();
    return 0;
}

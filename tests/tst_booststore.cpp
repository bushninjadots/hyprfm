#include <QtTest>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSignalSpy>
#include <QTemporaryDir>

#include "services/booststore.h"

class TestBoostStore : public QObject
{
    Q_OBJECT

private:
    QTemporaryDir m_dir;
    QString storePath() const { return m_dir.path() + "/boosts.json"; }
    QString folder(const QString &rel) const
    {
        const QString p = m_dir.path() + "/tree/" + rel;
        QDir().mkpath(p);
        return QDir(p).canonicalPath();
    }

private slots:
    void cleanup() { QFile::remove(storePath()); QFile::remove(storePath() + ".bad"); }

    void testEmptyWhenNoFile()
    {
        BoostStore store(storePath());
        QVERIFY(store.effectiveBoost(folder("a")).isEmpty());
        QVERIFY(!store.hasBoost(folder("a")));
    }

    void testSetAndReloadRoundTrip()
    {
        const QString a = folder("a");
        {
            BoostStore store(storePath());
            QSignalSpy spy(&store, &BoostStore::boostsChanged);
            store.setBoost(a, {{"tint", "#ff8800"}, {"tintStrength", 0.5}, {"viewMode", "list"}});
            QCOMPARE(spy.count(), 1);
            QCOMPARE(store.revision(), 1);
        }
        QFile f(storePath());
        QVERIFY(f.open(QIODevice::ReadOnly));
        const QJsonObject root = QJsonDocument::fromJson(f.readAll()).object();
        QCOMPARE(root.value("version").toInt(), 1);
        QVERIFY(root.value("boosts").toObject().contains(a));

        BoostStore again(storePath());
        const QVariantMap b = again.boostFor(a);
        QCOMPARE(b.value("tint").toString(), QStringLiteral("#ff8800"));
        QCOMPARE(b.value("viewMode").toString(), QStringLiteral("list"));
        QCOMPARE(b.value("tintStrength").toDouble(), 0.5);
    }

    void testUnknownKeysDropped()
    {
        BoostStore store(storePath());
        const QString a = folder("a");
        store.setBoost(a, {{"tint", "#112233"}, {"bogus", 1}});
        QVERIFY(!store.boostFor(a).contains("bogus"));
    }

    void testNearestAncestorWins()
    {
        BoostStore store(storePath());
        const QString a = folder("a"), ab = folder("a/b"), abc = folder("a/b/c");
        store.setBoost(a, {{"tint", "#111111"}});
        store.setBoost(ab, {{"tint", "#222222"}});
        QVariantMap e = store.effectiveBoost(abc);
        QCOMPARE(e.value("tint").toString(), QStringLiteral("#222222"));
        QCOMPARE(e.value("source").toString(), ab);
        e = store.effectiveBoost(a);
        QCOMPARE(e.value("tint").toString(), QStringLiteral("#111111"));
        QCOMPARE(e.value("source").toString(), a);
    }

    void testThisFolderOnlyStopsInheritance()
    {
        BoostStore store(storePath());
        const QString a = folder("a"), ab = folder("a/b");
        store.setBoost(a, {{"tint", "#111111"}, {"thisFolderOnly", true}});
        QCOMPARE(store.effectiveBoost(a).value("tint").toString(), QStringLiteral("#111111"));
        QVERIFY(store.effectiveBoost(ab).isEmpty());
    }

    void testThisFolderOnlyAncestorSkippedForHigherOne()
    {
        BoostStore store(storePath());
        const QString a = folder("a"), ab = folder("a/b"), abc = folder("a/b/c");
        store.setBoost(a, {{"tint", "#111111"}});
        store.setBoost(ab, {{"tint", "#222222"}, {"thisFolderOnly", true}});
        QCOMPARE(store.effectiveBoost(abc).value("source").toString(), a);
    }

    void testPickedZapPathsNotInherited()
    {
        BoostStore store(storePath());
        const QString a = folder("a"), ab = folder("a/b");
        store.setBoost(a, {{"zapPatterns", QStringList{"*.log"}}, {"zapPaths", QStringList{a + "/x.txt"}}});
        const QVariantMap own = store.effectiveBoost(a);
        QCOMPARE(own.value("zapPaths").toStringList(), QStringList{a + "/x.txt"});
        const QVariantMap child = store.effectiveBoost(ab);
        QCOMPARE(child.value("zapPatterns").toStringList(), QStringList{"*.log"});
        QVERIFY(child.value("zapPaths").toStringList().isEmpty());
    }

    void testResetSectionAndAutoRemove()
    {
        BoostStore store(storePath());
        const QString a = folder("a");
        store.setBoost(a, {{"tint", "#111111"}, {"tintStrength", 0.4}, {"fontFamily", "Inter"}, {"thisFolderOnly", true}});
        store.setBoost(a, {{"tint", "#111111"}, {"tintStrength", 0.4}, {"borderColor", "#AA0000"},
                           {"fontFamily", "Inter"}, {"thisFolderOnly", true}});
        QCOMPARE(store.boostFor(a).value("borderColor").toString(), QStringLiteral("#aa0000"));
        store.resetSection(a, "colours");
        QVERIFY(!store.boostFor(a).contains("tint"));
        QVERIFY(!store.boostFor(a).contains("borderColor"));
        QCOMPARE(store.boostFor(a).value("fontFamily").toString(), QStringLiteral("Inter"));
        store.resetSection(a, "text");
        QVERIFY(!store.hasBoost(a));   // only thisFolderOnly left → removed
    }

    void testZapPathKeepsSymlinkName()
    {
        const QString a = folder("s");
        QFile target(a + "/target.txt");
        QVERIFY(target.open(QIODevice::WriteOnly));
        target.close();
        QVERIFY(QFile::link(a + "/target.txt", a + "/link.txt"));
        QVERIFY(QFile::link(a, folder("") + "/alias"));
        BoostStore store(storePath());
        store.setBoost(a, {{"zapPaths", QStringList{a + "/link.txt", folder("") + "/alias/target.txt"}}});
        const QStringList zapped = store.boostFor(a).value("zapPaths").toStringList();
        QCOMPARE(zapped, QStringList({a + "/link.txt", a + "/target.txt"}));
    }

    void testWrongShapeKeptAsBad_data()
    {
        QTest::addColumn<QByteArray>("json");
        QTest::newRow("boosts is a list") << QByteArray(R"({"version":1,"boosts":[]})");
        QTest::newRow("boosts is a string") << QByteArray(R"({"version":1,"boosts":"x"})");
        QTest::newRow("future version") << QByteArray(R"({"version":2,"boosts":{}})");
    }

    void testWrongShapeKeptAsBad()
    {
        QFETCH(QByteArray, json);
        QFile f(storePath());
        QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
        f.write(json);
        f.close();
        QFile::remove(storePath() + ".bad");
        BoostStore store(storePath());
        QVERIFY(QFile::exists(storePath() + ".bad"));
        store.setBoost(folder("w"), {{"focus", true}});
        QFile bad(storePath() + ".bad");
        QVERIFY(bad.open(QIODevice::ReadOnly));
        QCOMPARE(bad.readAll(), json);
    }

    // "@labelN" names one of the theme's eight label colours (follows Matugen).
    void testThemeSlotColoursKept()
    {
        QTemporaryDir dir;
        BoostStore store(dir.path() + "/boosts.json");
        const QString a = dir.path();
        store.setBoost(a, {{"tint", "@label3"}, {"borderColor", "@label0"}, {"fontFamily", "Inter"}});
        QCOMPARE(store.boostFor(a).value("tint").toString(), QStringLiteral("@label3"));
        QCOMPARE(store.boostFor(a).value("borderColor").toString(), QStringLiteral("@label0"));
        store.setBoost(a, {{"tint", "@label8"}, {"borderColor", "@accent"}, {"fontFamily", "Inter"}});
        QVERIFY(!store.boostFor(a).contains("tint"));
        QVERIFY(!store.boostFor(a).contains("borderColor"));
    }

    // Hand-edited numbers are pulled into the range the panel offers.
    void testNumbersKeptInRange()
    {
        BoostStore store(storePath());
        const QString a = folder("range");
        store.setBoost(a, {{"tintStrength", 5.0}, {"textScale", 0.1}, {"gridColumns", 999.4}});
        QCOMPARE(store.boostFor(a).value("tintStrength").toDouble(), 1.0);
        QCOMPARE(store.boostFor(a).value("textScale").toDouble(), 0.75);
        QCOMPARE(store.boostFor(a).value("gridColumns").toInt(), 24);
        store.setBoost(a, {{"tintStrength", -2.0}, {"textScale", 9.0}, {"gridColumns", 0.0}});
        QCOMPARE(store.boostFor(a).value("tintStrength").toDouble(), 0.1);
        QCOMPARE(store.boostFor(a).value("textScale").toDouble(), 1.5);
        QCOMPARE(store.boostFor(a).value("gridColumns").toInt(), 1);
    }

    // Home behind a symlink (/home -> /var/home): the rename dialog passes the
    // link path, the Boost is stored under the real one.
    void testRenameThroughSymlinkedParent()
    {
        const QString real = folder("realhome");
        const QString link = m_dir.path() + "/linkhome";
        QFile::remove(link);
        QVERIFY(QFile::link(real, link));
        QVERIFY(QDir().mkpath(real + "/old"));
        BoostStore store(storePath());
        store.setBoost(link + "/old", {{"tint", "#112233"}});
        QVERIFY(store.hasBoost(real + "/old"));
        QVERIFY(QDir().rename(real + "/old", real + "/new"));
        store.renamePath(link + "/old", link + "/new");
        QVERIFY(store.hasBoost(real + "/new"));
        QVERIFY(!store.boostFor(real + "/new").isEmpty());
    }

    void testRemoveBoost()
    {
        BoostStore store(storePath());
        const QString a = folder("a");
        store.setBoost(a, {{"focus", true}});
        store.removeBoost(a);
        QVERIFY(!store.hasBoost(a));
        BoostStore again(storePath());
        QVERIFY(!again.hasBoost(a));
    }

    void testRenameMovesSubtree()
    {
        BoostStore store(storePath());
        const QString a = folder("a"), ab = folder("a/b");
        store.setBoost(a, {{"zapPaths", QStringList{a + "/x.txt"}}});
        store.setBoost(ab, {{"focus", true}});
        const QString renamed = m_dir.path() + "/tree/z";
        store.renamePath(a, renamed);
        QVERIFY(!store.hasBoost(a));
        QVERIFY(store.hasBoost(renamed));
        QVERIFY(store.hasBoost(renamed + "/b"));
        QCOMPARE(store.boostFor(renamed).value("zapPaths").toStringList(), QStringList{renamed + "/x.txt"});
    }

    void testCorruptFileKeptAsBad()
    {
        QFile f(storePath());
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write("{ this is not json");
        f.close();
        BoostStore store(storePath());
        QVERIFY(QFile::exists(storePath() + ".bad"));
        const QString a = folder("a");
        QVERIFY(store.effectiveBoost(a).isEmpty());
        store.setBoost(a, {{"focus", true}});
        QVERIFY(store.hasBoost(a));
    }

    void testWrongTypesIgnored()
    {
        QFile f(storePath());
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write(R"({"version":1,"boosts":{"/tmp":"nope","/x":{"tintStrength":"high","focus":true}}})");
        f.close();
        BoostStore store(storePath());
        QVERIFY(!store.hasBoost("/tmp"));
        QVERIFY(!store.boostFor("/x").contains("tintStrength"));
        QVERIFY(store.boostFor("/x").value("focus").toBool());
    }

    void testTrailingSlashAndTildeNormalised()
    {
        BoostStore store(storePath());
        const QString a = folder("a");
        store.setBoost(a + "/", {{"focus", true}});
        QVERIFY(store.hasBoost(a));
        store.setBoost("~/", {{"focus", true}});
        QVERIFY(store.hasBoost(QDir::homePath()));
    }
};

QTEST_GUILESS_MAIN(TestBoostStore)
#include "tst_booststore.moc"

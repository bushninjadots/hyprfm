// Pure decisions behind the Zen layout (src/qml/zen/ZenLogic.mjs), loaded
// as the ES module QML imports and called through QJSEngine.
#include <QTest>
#include <QJSEngine>
#include <QJSValue>
#include <QJsonArray>
#include <QJsonDocument>

class TestZenLogic : public QObject
{
    Q_OBJECT

    QJSEngine engine;
    QJSValue logic;

    QJSValue call(const char *name, const QJSValueList &args)
    {
        QJSValue fn = logic.property(QString::fromLatin1(name));
        if (!fn.isCallable())
            qFatal("ZenLogic.%s is not exported", name);
        QJSValue result = fn.call(args);
        if (result.isError())
            qFatal("ZenLogic.%s threw: %s", name, qPrintable(result.toString()));
        return result;
    }

private slots:
    void initTestCase()
    {
        logic = engine.importModule(QStringLiteral(QML_SOURCE_DIR "/zen/ZenLogic.mjs"));
        QVERIFY2(!logic.isError(), qPrintable(logic.toString()));
    }

    void testAddressInputKind_data()
    {
        QTest::addColumn<QString>("input");
        QTest::addColumn<QString>("expected");
        QTest::newRow("empty") << "" << "none";
        QTest::newRow("blank") << "   " << "none";
        QTest::newRow("tilde") << "~" << "path";
        QTest::newRow("tilde with space") << "~/My Files" << "path";
        QTest::newRow("root") << "/" << "path";
        QTest::newRow("absolute") << "/etc/hosts" << "path";
        QTest::newRow("padded absolute") << "  /tmp " << "path";
        QTest::newRow("smb") << "smb://nas/share" << "path";
        QTest::newRow("trash") << "trash:///" << "path";
        QTest::newRow("sftp") << "sftp://me@host/x" << "path";
        QTest::newRow("relative words") << "notes/today" << "search";
        QTest::newRow("words") << "budget 2026" << "search";
        QTest::newRow("drive letter") << "C:" << "search";
    }

    void testAddressInputKind()
    {
        QFETCH(QString, input);
        QFETCH(QString, expected);
        QCOMPARE(call("addressInputKind", {QJSValue(input)}).toString(), expected);
    }

    void testEssentialTiles()
    {
        QJSValue exists = engine.evaluate(
            QStringLiteral("(p) => ['/h', '/h/Downloads', '/h/Projects'].includes(p)"));
        QJSValue paths = engine.toScriptValue(QStringList{
            "/h", "/h/Downloads", "/h/Pictures", "", "/h/Downloads", "/h/Projects"});
        const QVariantList tiles =
            call("essentialTiles", {paths, QJSValue("/h"), exists}).toVariant().toList();
        QCOMPARE(tiles.size(), 3);
        auto tile = [&](int i) { return tiles.at(i).toMap(); };
        QCOMPARE(tile(0).value("path").toString(), QString("/h"));
        QCOMPARE(tile(0).value("name").toString(), QString("Home"));
        QCOMPARE(tile(0).value("icon").toString(), QString("go-home"));
        QCOMPARE(tile(1).value("path").toString(), QString("/h/Downloads"));
        QCOMPARE(tile(1).value("name").toString(), QString("Downloads"));
        QCOMPARE(tile(1).value("icon").toString(), QString("folder-download"));
        QCOMPARE(tile(2).value("path").toString(), QString("/h/Projects"));
        QCOMPARE(tile(2).value("name").toString(), QString("Projects"));
        QCOMPARE(tile(2).value("icon").toString(), QString("folder"));
    }

    void testEssentialTilesKnownIcons()
    {
        QJSValue exists = engine.evaluate(QStringLiteral("(p) => true"));
        QJSValue paths = engine.toScriptValue(QStringList{
            "/h/Documents", "/h/Pictures", "/h/Music", "/h/Videos", "/h/Desktop", "/other/Music/"});
        const QVariantList tiles =
            call("essentialTiles", {paths, QJSValue("/h"), exists}).toVariant().toList();
        QStringList icons;
        for (const QVariant &t : tiles)
            icons << t.toMap().value("icon").toString();
        QCOMPARE(icons, QStringList({"folder-documents", "folder-pictures", "folder-music",
                                     "folder-videos", "user-desktop", "folder"}));
        QCOMPARE(tiles.last().toMap().value("name").toString(), QString("Music"));
    }

    void testCompactSidebarVisible_data()
    {
        QTest::addColumn<bool>("compact");
        QTest::addColumn<double>("pointerX");
        QTest::addColumn<bool>("onRight");
        QTest::addColumn<bool>("hovered");
        QTest::addColumn<bool>("keyboardReveal");
        QTest::addColumn<bool>("expected");
        QTest::newRow("not compact") << false << 500.0 << false << false << false << true;
        QTest::newRow("compact, centre") << true << 500.0 << false << false << false << false;
        QTest::newRow("compact, left edge") << true << 3.0 << false << false << false << true;
        QTest::newRow("compact, left edge but sidebar right") << true << 3.0 << true << false << false << false;
        QTest::newRow("compact, right edge") << true << 996.0 << true << false << false << true;
        QTest::newRow("compact, just outside edge") << true << 7.0 << false << false << false << false;
        QTest::newRow("compact, over floating sidebar") << true << 120.0 << false << true << false << true;
        QTest::newRow("compact, keyboard reveal") << true << 500.0 << false << false << true << true;
        QTest::newRow("compact, pointer outside window") << true << -1.0 << false << false << false << false;
    }

    void testCompactSidebarVisible()
    {
        QFETCH(bool, compact);
        QFETCH(double, pointerX);
        QFETCH(bool, onRight);
        QFETCH(bool, hovered);
        QFETCH(bool, keyboardReveal);
        QFETCH(bool, expected);
        QJSValue state = engine.newObject();
        state.setProperty("compact", compact);
        state.setProperty("pointerX", pointerX);
        state.setProperty("windowWidth", 1000);
        state.setProperty("sidebarWidth", 240);
        state.setProperty("onRight", onRight);
        state.setProperty("hovered", hovered);
        state.setProperty("keyboardReveal", keyboardReveal);
        QCOMPARE(call("compactSidebarVisible", {state}).toBool(), expected);
    }
};

QTEST_GUILESS_MAIN(TestZenLogic)
#include "tst_zenlogic.moc"

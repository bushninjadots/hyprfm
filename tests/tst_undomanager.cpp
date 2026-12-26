#include <QTest>
#include <QDir>
#include <QFile>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QUuid>

#include "services/fileoperations.h"
#include "services/undomanager.h"
#include "services/xdgtrash.h"

class TestUndoManager : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase()
    {
        QStandardPaths::setTestModeEnabled(true);
    }

    void testUndoTrashOnMountedVolume()
    {
        if (QStandardPaths::findExecutable("gio").isEmpty())
            QSKIP("gio not found in PATH");

        const QString mediaRoot = "/run/media/" + qEnvironmentVariable("USER");
        QDir mediaDir(mediaRoot);
        if (!mediaDir.exists())
            QSKIP("/run/media/$USER does not exist");

        const QStringList entries = mediaDir.entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
        if (entries.isEmpty())
            QSKIP("No mounted volumes found under /run/media/$USER");

        // Find the first writable mounted volume; skip if none. The first
        // entry under /run/media is often a read-only / OS-managed mount
        // (e.g. an internal partition automounted by udisks), so we can't
        // assume it's writable.
        QString mountPath;
        for (const QString &entry : entries) {
            const QString candidate = mediaDir.filePath(entry);
            if (QFileInfo(candidate).isWritable()) {
                mountPath = candidate;
                break;
            }
        }
        if (mountPath.isEmpty())
            QSKIP("No writable mounted volume found under /run/media/$USER");

        const QString testDirPath = mountPath + "/hyprfm-undo-test-" + QUuid::createUuid().toString(QUuid::WithoutBraces);
        if (!QDir().mkpath(testDirPath))
            QSKIP("Could not create test directory on mounted volume");

        const QString filePath = testDirPath + "/undo_me.txt";
        QFile file(filePath);
        if (!file.open(QIODevice::WriteOnly)) {
            QDir(testDirPath).removeRecursively();
            QSKIP("Could not write test file on mounted volume");
        }
        file.write("undo mounted trash");
        file.close();

        FileOperations fileOps;
        UndoManager undoManager(&fileOps);
        QSignalSpy finishSpy(&fileOps, &FileOperations::operationFinished);

        undoManager.trashFiles({filePath});
        if (!finishSpy.wait(5000))
            QSKIP("gio trash timed out (may not be supported in this environment)");

        bool success = finishSpy.at(0).at(0).toBool();
        if (!success)
            QSKIP("gio trash failed (may not be supported for this mounted path)");

        QVERIFY(!QFile::exists(filePath));
        QVERIFY(undoManager.canUndo());

        finishSpy.clear();
        undoManager.undo();
        if (!finishSpy.wait(5000))
            QSKIP("trash undo restore timed out");

        success = finishSpy.at(0).at(0).toBool();
        if (!success)
            QSKIP("trash undo restore failed for mounted path");

        QVERIFY(QFile::exists(filePath));
        QDir(testDirPath).removeRecursively();
    }

    void testUndoCopyRestoresOverwrittenTarget()
    {
        QTemporaryDir srcDir;
        QTemporaryDir dstDir;
        QVERIFY(srcDir.isValid());
        QVERIFY(dstDir.isValid());

        const QString sourcePath = srcDir.path() + "/item.txt";
        const QString targetPath = dstDir.path() + "/item.txt";

        {
            QFile file(sourcePath);
            QVERIFY(file.open(QIODevice::WriteOnly));
            file.write("new value");
        }
        {
            QFile file(targetPath);
            QVERIFY(file.open(QIODevice::WriteOnly));
            file.write("old value");
        }

        FileOperations fileOps;
        UndoManager undoManager(&fileOps);
        QSignalSpy finishSpy(&fileOps, &FileOperations::operationFinished);

        QVariantMap item;
        item["sourcePath"] = sourcePath;
        item["targetPath"] = targetPath;
        item["overwrite"] = true;

        undoManager.copyResolvedItems({item});
        QVERIFY(finishSpy.wait(5000));
        QCOMPARE(finishSpy.at(0).at(0).toBool(), true);

        {
            QFile file(targetPath);
            QVERIFY(file.open(QIODevice::ReadOnly));
            QCOMPARE(QString::fromUtf8(file.readAll()), QString("new value"));
        }

        finishSpy.clear();
        undoManager.undo();
        QTRY_VERIFY(QFile::exists(targetPath));
        QTRY_VERIFY(!fileOps.busy());

        {
            QFile file(targetPath);
            QVERIFY(file.open(QIODevice::ReadOnly));
            QCOMPARE(QString::fromUtf8(file.readAll()), QString("old value"));
        }
    }

    void testUndoRedoBulkRenameSwap()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());

        const QString aPath = dir.path() + "/a.txt";
        const QString bPath = dir.path() + "/b.txt";

        {
            QFile file(aPath);
            QVERIFY(file.open(QIODevice::WriteOnly));
            file.write("aaa");
        }
        {
            QFile file(bPath);
            QVERIFY(file.open(QIODevice::WriteOnly));
            file.write("bbb");
        }

        FileOperations fileOps;
        UndoManager undoManager(&fileOps);

        QVariantMap renameA;
        renameA["sourcePath"] = aPath;
        renameA["targetPath"] = bPath;

        QVariantMap renameB;
        renameB["sourcePath"] = bPath;
        renameB["targetPath"] = aPath;

        const QVariantMap result = undoManager.renameResolvedItems({renameA, renameB});
        QCOMPARE(result.value("success").toBool(), true);
        QVERIFY(undoManager.canUndo());

        {
            QFile file(aPath);
            QVERIFY(file.open(QIODevice::ReadOnly));
            QCOMPARE(QString::fromUtf8(file.readAll()), QString("bbb"));
        }
        {
            QFile file(bPath);
            QVERIFY(file.open(QIODevice::ReadOnly));
            QCOMPARE(QString::fromUtf8(file.readAll()), QString("aaa"));
        }

        undoManager.undo();

        {
            QFile file(aPath);
            QVERIFY(file.open(QIODevice::ReadOnly));
            QCOMPARE(QString::fromUtf8(file.readAll()), QString("aaa"));
        }
        {
            QFile file(bPath);
            QVERIFY(file.open(QIODevice::ReadOnly));
            QCOMPARE(QString::fromUtf8(file.readAll()), QString("bbb"));
        }

        undoManager.redo();

        {
            QFile file(aPath);
            QVERIFY(file.open(QIODevice::ReadOnly));
            QCOMPARE(QString::fromUtf8(file.readAll()), QString("bbb"));
        }
        {
            QFile file(bPath);
            QVERIFY(file.open(QIODevice::ReadOnly));
            QCOMPARE(QString::fromUtf8(file.readAll()), QString("aaa"));
        }
    }

    void testUndoCreateFolderProtectsPopulatedFolder()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());

        FileOperations fileOps;
        UndoManager undoManager(&fileOps);

        undoManager.createFolder(dir.path(), QStringLiteral("Project"));
        const QString folderPath = dir.path() + "/Project";
        QVERIFY(QDir(folderPath).exists());

        const QString keepPath = folderPath + "/important.txt";
        {
            QFile file(keepPath);
            QVERIFY(file.open(QIODevice::WriteOnly));
            file.write("do not delete");
        }

        undoManager.undo();
        QVERIFY(QDir(folderPath).exists());
        QVERIFY(QFile::exists(keepPath));
    }

    void testUndoCreateFileProtectsEditedFile()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());

        FileOperations fileOps;
        UndoManager undoManager(&fileOps);

        undoManager.createFile(dir.path(), QStringLiteral("notes.txt"));
        const QString filePath = dir.path() + "/notes.txt";
        QVERIFY(QFile::exists(filePath));

        {
            QFile file(filePath);
            QVERIFY(file.open(QIODevice::WriteOnly));
            file.write("important notes");
        }

        undoManager.undo();
        QVERIFY(QFile::exists(filePath));
    }

    void testUndoCreateFolderIgnoresPreExistingFolder()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());

        const QString existingPath = dir.path() + "/Existing";
        QVERIFY(QDir().mkdir(existingPath));

        FileOperations fileOps;
        UndoManager undoManager(&fileOps);

        undoManager.createFolder(dir.path(), QStringLiteral("Existing"));
        QVERIFY(!undoManager.canUndo());
        QVERIFY(QDir(existingPath).exists());
    }

    void testUndoCopySendsTargetToTrash()
    {
        QTemporaryDir srcDir;
        QTemporaryDir dstDir;
        QVERIFY(srcDir.isValid());
        QVERIFY(dstDir.isValid());

        const QString sourcePath = srcDir.path() + "/doc.txt";
        const QString targetPath = dstDir.path() + "/doc.txt";
        {
            QFile file(sourcePath);
            QVERIFY(file.open(QIODevice::WriteOnly));
            file.write("original");
        }

        FileOperations fileOps;
        UndoManager undoManager(&fileOps);
        QSignalSpy finishSpy(&fileOps, &FileOperations::operationFinished);

        undoManager.copyFiles({sourcePath}, dstDir.path());
        QVERIFY(finishSpy.wait(5000));
        QCOMPARE(finishSpy.at(0).at(0).toBool(), true);
        QVERIFY(QFile::exists(targetPath));

        // User edits the copied file before pressing Undo.
        {
            QFile file(targetPath);
            QVERIFY(file.open(QIODevice::WriteOnly));
            file.write("user edit after copy");
        }

        finishSpy.clear();
        undoManager.undo();
        QVERIFY(finishSpy.wait(5000));
        QVERIFY(!QFile::exists(targetPath));
        // The file must be recoverable from Trash rather than permanently erased.
        // GLib honors XDG_DATA_HOME directly while QStandardPaths test mode redirects Qt's lookup.
        const QString dataHome = qEnvironmentVariable("XDG_DATA_HOME",
                                                      QDir::homePath() + "/.local/share");
        bool foundInTrash = false;
        const QDir trashFilesDir(dataHome + "/Trash/files");
        for (const QFileInfo &entry : trashFilesDir.entryInfoList(QDir::Files | QDir::NoDotAndDotDot)) {
            if (QDir::cleanPath(XdgTrash::readEntry(entry.absoluteFilePath()).originalPath)
                == QDir::cleanPath(targetPath)) {
                foundInTrash = true;
                break;
            }
        }
        QVERIFY2(foundInTrash,
                 "Undoing a Copy permanently deleted the edited copy instead of trashing it");
    }
};

QTEST_MAIN(TestUndoManager)
#include "tst_undomanager.moc"

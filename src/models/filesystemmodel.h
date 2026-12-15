#pragma once

#include <QAbstractListModel>
#include <QRegularExpression>
#include <QFileSystemWatcher>
#include <QTimer>
#include <QFileInfo>
#include <QHash>
#include <QStorageInfo>
#include <QPointer>
#include <QFutureWatcher>
#include <QDir>
#include <QList>
#include <QProcess>
#include <QString>
#include <QSet>
#include <QVariantList>
#include <QVariantMap>
#include <limits>
#include <memory>

class GitStatusService;
class KnowledgeService;

class FileSystemModel : public QAbstractListModel
{
    Q_OBJECT
    Q_PROPERTY(QString rootPath READ rootPath NOTIFY rootPathChanged)
    Q_PROPERTY(bool showHidden READ showHidden WRITE setShowHidden NOTIFY showHiddenChanged)
    // Zen Boosts "zap": names (case-insensitive globs) and paths left out of
    // the listing — hidden from view only, never touched on disk.
    Q_PROPERTY(QStringList zapPatterns READ zapPatterns WRITE setZapPatterns NOTIFY zapChanged)
    Q_PROPERTY(QStringList zapPaths READ zapPaths WRITE setZapPaths NOTIFY zapChanged)
    Q_PROPERTY(bool zapRevealed READ zapRevealed WRITE setZapRevealed NOTIFY zapChanged)
    Q_PROPERTY(int zappedCount READ zappedCount NOTIFY zappedCountChanged)
    Q_PROPERTY(int fileCount READ fileCount NOTIFY countsChanged)
    Q_PROPERTY(int folderCount READ folderCount NOTIFY countsChanged)
    // Space on the filesystem holding rootPath, or -1 where a filesystem is
    // not what the listing is. countsChanged is the notify signal because the
    // listing and the disk figures are refreshed by the same events.
    Q_PROPERTY(qint64 diskFree READ diskFree NOTIFY countsChanged)
    Q_PROPERTY(qint64 diskTotal READ diskTotal NOTIFY countsChanged)
    Q_PROPERTY(bool isLoading READ isLoading NOTIFY isLoadingChanged)
    // Why the folder could not be listed ("" when it could). Without it an
    // unreadable folder looks the same as an empty one (#74).
    Q_PROPERTY(QString loadError READ loadError NOTIFY loadErrorChanged)

public:
    enum Roles {
        FileNameRole = Qt::UserRole + 1,
        FilePathRole,
        FileSizeRole,
        FileSizeTextRole,
        FileTypeRole,
        FileModifiedRole,
        FileModifiedTextRole,
        FilePermissionsRole,
        IsDirRole,
        IsSymlinkRole,
        FileIconNameRole,
        GitStatusRole,
        GitStatusIconRole,
        // True when the file is an image / video that the thumbnailer can
        // render. Computed via QMimeDatabase so it correctly handles
        // ambiguous extensions like .ts (TypeScript vs MPEG-TS).
        HasImagePreviewRole,
        HasVideoPreviewRole,
        HasPdfPreviewRole,
        // Optional detailed-view columns.
        FileOwnerRole,
        FileGroupRole,
        FileCreatedTextRole,
        FileAccessedTextRole,
        FileExtensionRole,
        MimeTypeRole,
        SymlinkTargetRole,
        KnowledgeSummaryRole,
        RatingRole,
        TagsRole,
        PageCountRole,
    };
    Q_ENUM(Roles)

    explicit FileSystemModel(QObject *parent = nullptr);
    ~FileSystemModel() override;

    int rowCount(const QModelIndex &parent = QModelIndex()) const override;
    QVariant data(const QModelIndex &index, int role = Qt::DisplayRole) const override;
    QHash<int, QByteArray> roleNames() const override;

    QString rootPath() const;
    bool showHidden() const;
    QStringList zapPatterns() const { return m_zapPatterns; }
    void setZapPatterns(const QStringList &patterns);
    QStringList zapPaths() const { return m_zapPaths; }
    void setZapPaths(const QStringList &paths);
    bool zapRevealed() const { return m_zapRevealed; }
    void setZapRevealed(bool revealed);
    int zappedCount() const { return m_zappedCount; }
    // True for a row that is only listed because zapped items are revealed.
    Q_INVOKABLE bool isZappedRow(int row) const;
    int fileCount() const;
    int folderCount() const;
    bool isLoading() const;
    QString loadError() const { return m_loadError; }

    Q_INVOKABLE void setRootPath(const QString &path);
    void setHiddenLast(bool last);
    Q_INVOKABLE void setShowHidden(bool show);
    Q_INVOKABLE QString filePath(int row) const;
    Q_INVOKABLE bool isDir(int row) const;
    Q_INVOKABLE QString fileName(int row) const;
    Q_INVOKABLE void sortByColumn(const QString &column, bool ascending);
    Q_INVOKABLE void refresh();
    Q_INVOKABLE QVariantMap fileProperties(const QString &path) const;
    Q_INVOKABLE QVariantMap folderItemCounts(const QStringList &paths) const { return countFolderItems(paths); }
    // Same counts, computed on a worker; returns the id folderItemCountsReady carries.
    Q_INVOKABLE int requestFolderItemCounts(const QStringList &paths);
    Q_INVOKABLE QVariantList availableApps(const QString &mimeType) const;
    Q_INVOKABLE QString defaultApp(const QString &mimeType) const;
    Q_INVOKABLE void setDefaultApp(const QString &mimeType, const QString &desktopFile);
    Q_INVOKABLE QVariantList allInstalledApps() const;
    Q_INVOKABLE bool setFilePermissions(const QString &path, int ownerAccess, int groupAccess, int otherAccess);
    Q_INVOKABLE QString homePath() const;
    Q_INVOKABLE QString standardPath(const QString &key) const;
    Q_INVOKABLE QVariantList pathSuggestions(const QString &input, int limit = 8) const;

    // Tests need a predictable "rowCount is correct right after setRootPath()"
    // guarantee, so expose a switch that runs local scans on the calling
    // thread. Production code leaves this false and benefits from the
    // non-blocking QtConcurrent path.
    void setSynchronousReload(bool on) { m_synchronousReload = on; }

    void setGitStatusService(GitStatusService *service);
    void setKnowledgeService(KnowledgeService *service);
    Q_INVOKABLE void refreshKnowledgeForVisibleRows();
    // Bounded demand for the knowledge cache. Views report the rows they
    // actually show so refreshes cover that page instead of guessing from the
    // last role reads. A non-positive count clears the range and restores the
    // recent-role-read fallback used when no viewport information exists.
    Q_INVOKABLE void setVisibleRowRange(int firstRow, int rowCount);

    qint64 diskFree() const;
    qint64 diskTotal() const;

signals:
    void rootPathChanged();
    void showHiddenChanged();
    void zapChanged();
    void zappedCountChanged();
    void countsChanged();
    void isLoadingChanged();
    void loadErrorChanged();
    void watchedDirectoryChanged(const QString &path);
    // The full properties of a remote location fileProperties() answered
    // with a pending placeholder.
    void remotePropertiesReady(const QString &path, const QVariantMap &properties);
    void folderItemCountsReady(int requestId, const QVariantMap &counts);

private:
    static constexpr qint64 kNoTime = std::numeric_limits<qint64>::min();

    // Lazy per-row display cache. QMimeDatabase / QLocale / permission-string
    // work is deferred until data() actually asks for it, so navigation into
    // a directory with thousands of files doesn't pay for rows the view will
    // never render. First access populates all derived fields together.
    struct Details {
        QString iconName;
        QString fileType;
        QString sizeText;
        QString modifiedText;
        QString permissionsText;
        QString owner;
        QString group;
        QString createdText;
        QString accessedText;
        QString mimeType;   // also filled alone by a MimeTypeRole read
        bool hasImagePreview = false;
        bool hasVideoPreview = false;
        bool hasPdfPreview = false;
        bool populated = false;
    };

    // One row of a local listing: only what every row needs, ~100 bytes.
    // It used to hold a QFileInfo (~900 bytes with its cached paths and
    // metadata) plus the display strings inline, ~12 MB per 10,000 files.
    // The directory is m_entryPrefix; the strings live in Details, allocated
    // the first time a row is shown.
    // size and modifiedMs need a stat, which the scan only has for free when
    // QDir sorted by size or time; otherwise the first read of either stats
    // that one file (see ensureStat), so the scan never stats every entry.
    struct Entry {
        QString name;
        mutable qint64 size = 0;            // 0 for directories
        mutable qint64 modifiedMs = kNoTime;
        bool isDir = false;
        bool isSymLink = false;
        mutable bool statted = false;
        mutable std::shared_ptr<Details> details;
    };
    static Entry entryFromInfo(const QFileInfo &info, bool statted);
    static QList<Entry> readLocalEntries(const QString &rootPath, bool showHidden, bool wantStat,
                                         int *error = nullptr);
    static void sortEntries(QList<Entry> &entries, QDir::SortFlags flags, bool hiddenLast = false);
    static QVariantMap countFolderItems(const QStringList &paths);
    void ensureStat(const Entry &entry, const QFileInfo &info) const;
    void ensureStat(const Entry &entry) const;
    QString entryPath(const Entry &entry) const { return m_entryPrefix + entry.name; }
    Details &detailsOf(const Entry &entry) const;

    // Packaged so the worker can carry its own generation number back to
    // the handler, letting us drop results from scans the user has already
    // navigated away from even if the QFutureWatcher fired.
    struct LocalReloadResult {
        quint64 generation = 0;
        QList<Entry> entries;
        int error = 0;   // errno from opening the folder
    };

    void ensurePopulated(const Entry &entry) const;

    void reload();
    void reloadLocal();
    void reloadRemote();
    void startRemoteList(const QString &rootPath, int generation, bool afterMount);
    void startRemoteMount(const QString &rootPath, int generation);
    void reloadTrash();
    void cancelRemoteReload();
    void applyRemoteReload(const QString &rootPath, const QByteArray &output);
    // Local scans go through a QtConcurrent future so the GUI thread never
    // blocks on QDir::entryInfoList. Generation counter ensures stale
    // results (user navigated away mid-scan) are discarded.
    void scheduleLocalReload(bool tryDiff);
    void cancelLocalReload();
    void applyLocalReload(LocalReloadResult result, bool tryDiff);
    static LocalReloadResult scanLocalEntries(quint64 generation,
                                              const QString &rootPath,
                                              bool showHidden,
                                              QDir::SortFlags sortFlags,
                                              bool hiddenLast);
    QList<Entry> currentLocalEntries() const;
    void updateLocalCounts();
    bool applyLocalDiff(const QList<Entry> &newEntries);
    bool isTrashRoot() const;
    bool isRemoteRoot() const;
    QVariantMap remoteFileProperties(const QString &path) const;
    QVariantMap trashFileProperties(const QString &path) const;
    const QVariantMap *findTrashEntry(const QString &path) const;
    void setIsLoading(bool loading);

    // QStorageInfo for rootPath, or an invalid one where reporting a disk
    // would mislead.
    QStorageInfo rootStorage() const;

    QString m_rootPath;
    mutable QString m_zapCanonicalKey;    // m_rootPath the resolved root below belongs to
    mutable QString m_zapCanonicalRoot;
    QString m_entryPrefix;  // m_rootPath as an absolute path ending in '/'
    bool m_showHidden = false;
    QStringList m_zapPatterns;
    QList<QRegularExpression> m_zapRegexes;
    QStringList m_zapPaths;
    QSet<QString> m_zapPathSet;
    bool m_zapRevealed = false;
    int m_zappedCount = 0;
    bool zapActive() const { return !m_zapRegexes.isEmpty() || !m_zapPathSet.isEmpty(); }
    bool isZapped(const QString &name, const QString &path) const;
    QString childPath(const QString &name) const;
    void setZappedCount(int count);
    bool m_hiddenLast = false;
    QList<Entry> m_entries;
    QList<QVariantMap> m_remoteEntries;
    QSet<QString> m_remotePropertiesPending;
    int m_folderCountRequest = 0;
    QList<QVariantMap> m_trashEntries;
    int m_fileCount = 0;
    int m_folderCount = 0;
    GitStatusService *m_gitService = nullptr;
    QProcess *m_remoteReloadProcess = nullptr;
    int m_remoteReloadGeneration = 0;
    QFutureWatcher<LocalReloadResult> *m_localReloadWatcher = nullptr;
    quint64 m_localReloadGeneration = 0;
    bool m_localReloadTryDiff = false;
    bool m_synchronousReload = false;
    QFileSystemWatcher m_watcher;
    QTimer m_refreshDebounce;
    QDir::SortFlags m_sortFlags = QDir::Name | QDir::DirsFirst | QDir::IgnoreCase;
    QString m_sortColumn = "name";
    bool m_sortAscending = true;
    bool m_isLoading = false;
    QString m_loadError;
    void setLoadError(int error);

private slots:
    void handleKnowledgeBatchReady(int requestId, const QVariantList &rows);
    void handleKnowledgeChanged(const QString &pathKey);

private:
    static bool isLocalKnowledgePath(const QString &path);
    static QString knowledgeCacheKey(const QString &path);
    QVariantMap knowledgeForPath(const QString &path, bool allowRequest) const;
    void queueKnowledgePath(const QString &path);
    void dispatchKnowledgeRequest();
    void requestAllKnowledgeForSort();
    void scheduleKnowledgeSort();
    void storeKnowledgeSummary(const QString &key, const QVariantMap &summary);
    void removeKnowledgeSummary(const QString &key);
    void sortEntriesByRating(QList<Entry> *entries) const;
    void sortCurrentRowsByRating();

    QPointer<QObject> m_knowledgeService;
    QTimer m_knowledgeDebounce;
    QTimer m_knowledgeSortDebounce;
    QHash<QString, QVariantMap> m_knowledgeCache;
    // Insertion order of m_knowledgeCache, used to evict the oldest summaries
    // once the per-directory budget is exceeded.
    QStringList m_knowledgeCacheOrder;
    QHash<QString, QString> m_knowledgePathKeys;
    QHash<QString, QString> m_knowledgePendingPaths;
    QStringList m_knowledgeLatestPaths;
    QStringList m_knowledgeRecentPaths;
    int m_knowledgeLatestRequestId = -1;
    int m_visibleRowFirst = -1;
    int m_visibleRowCount = 0;
};

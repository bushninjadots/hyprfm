#include "models/searchproxymodel.h"
#include "models/filesystemmodel.h"
#include <QDateTime>
#include <QMimeDatabase>

SearchProxyModel::SearchProxyModel(QObject *parent)
    : QSortFilterProxyModel(parent)
{
    setFilterCaseSensitivity(Qt::CaseInsensitive);
    for (auto sig : {&QAbstractItemModel::rowsInserted, &QAbstractItemModel::rowsRemoved})
        connect(this, sig, this, &SearchProxyModel::countChanged);
    connect(this, &QAbstractItemModel::modelReset, this, &SearchProxyModel::countChanged);
    connect(this, &QAbstractItemModel::layoutChanged, this, &SearchProxyModel::countChanged);
}

QString SearchProxyModel::searchQuery() const { return m_searchQuery; }

void SearchProxyModel::setSearchQuery(const QString &query)
{
    if (m_searchQuery == query) return;
#if QT_VERSION >= QT_VERSION_CHECK(6, 9, 0)
    beginFilterChange();
#endif
    m_searchQuery = query;

    m_isGlob = query.contains('*') || query.contains('?') || query.contains('[')
               || query.startsWith('^') || query.endsWith('$');

    if (m_isGlob) {
        QString pattern = QRegularExpression::wildcardToRegularExpression(query);
        m_regex = QRegularExpression(pattern, QRegularExpression::CaseInsensitiveOption);
    }

#if QT_VERSION >= QT_VERSION_CHECK(6, 9, 0)
    endFilterChange(QSortFilterProxyModel::Direction::Rows);
#else
    invalidateFilter();
#endif
    emit searchQueryChanged();
    emit searchActiveChanged();
}

QString SearchProxyModel::fileTypeFilter() const { return m_fileTypeFilter; }

void SearchProxyModel::setFileTypeFilter(const QString &filter)
{
    if (m_fileTypeFilter == filter) return;
#if QT_VERSION >= QT_VERSION_CHECK(6, 9, 0)
    beginFilterChange();
    m_fileTypeFilter = filter;
    endFilterChange(QSortFilterProxyModel::Direction::Rows);
#else
    m_fileTypeFilter = filter;
    invalidateFilter();
#endif
    emit fileTypeFilterChanged();
    emit searchActiveChanged();
}

QString SearchProxyModel::dateFilter() const { return m_dateFilter; }

void SearchProxyModel::setDateFilter(const QString &filter)
{
    if (m_dateFilter == filter) return;
#if QT_VERSION >= QT_VERSION_CHECK(6, 9, 0)
    beginFilterChange();
    m_dateFilter = filter;
    endFilterChange(QSortFilterProxyModel::Direction::Rows);
#else
    m_dateFilter = filter;
    invalidateFilter();
#endif
    emit dateFilterChanged();
    emit searchActiveChanged();
}

QString SearchProxyModel::sizeFilter() const { return m_sizeFilter; }

void SearchProxyModel::setSizeFilter(const QString &filter)
{
    if (m_sizeFilter == filter) return;
#if QT_VERSION >= QT_VERSION_CHECK(6, 9, 0)
    beginFilterChange();
    m_sizeFilter = filter;
    endFilterChange(QSortFilterProxyModel::Direction::Rows);
#else
    m_sizeFilter = filter;
    invalidateFilter();
#endif
    emit sizeFilterChanged();
    emit searchActiveChanged();
}

bool SearchProxyModel::searchActive() const
{
    return !m_searchQuery.isEmpty() || !m_fileTypeFilter.isEmpty()
           || !m_dateFilter.isEmpty() || !m_sizeFilter.isEmpty();
}

bool SearchProxyModel::isGlobPattern() const { return m_isGlob; }

void SearchProxyModel::switchSourceModel(QAbstractItemModel *model)
{
    setSourceModel(model);
}

void SearchProxyModel::clearSearch()
{
#if QT_VERSION >= QT_VERSION_CHECK(6, 9, 0)
    beginFilterChange();
#endif
    m_searchQuery.clear();
    m_fileTypeFilter.clear();
    m_dateFilter.clear();
    m_sizeFilter.clear();
    m_isGlob = false;
    m_regex = QRegularExpression();
#if QT_VERSION >= QT_VERSION_CHECK(6, 9, 0)
    endFilterChange(QSortFilterProxyModel::Direction::Rows);
#else
    invalidateFilter();
#endif
    emit searchQueryChanged();
    emit fileTypeFilterChanged();
    emit dateFilterChanged();
    emit sizeFilterChanged();
    emit searchActiveChanged();
}

QString SearchProxyModel::filePath(int row) const
{
    QModelIndex proxyIdx = index(row, 0);
    if (!proxyIdx.isValid()) return {};
    QModelIndex srcIdx = mapToSource(proxyIdx);
    return sourceModel()->data(srcIdx, FileSystemModel::FilePathRole).toString();
}

bool SearchProxyModel::isDir(int row) const
{
    QModelIndex proxyIdx = index(row, 0);
    if (!proxyIdx.isValid()) return false;
    QModelIndex srcIdx = mapToSource(proxyIdx);
    return sourceModel()->data(srcIdx, FileSystemModel::IsDirRole).toBool();
}

QString SearchProxyModel::fileName(int row) const
{
    QModelIndex proxyIdx = index(row, 0);
    if (!proxyIdx.isValid()) return {};
    QModelIndex srcIdx = mapToSource(proxyIdx);
    return sourceModel()->data(srcIdx, FileSystemModel::FileNameRole).toString();
}

bool SearchProxyModel::isZapped(const QModelIndex &idx) const
{
    if (m_zapRegexes.isEmpty() && m_zapPathSet.isEmpty())
        return false;
    if (!m_zapPathSet.isEmpty()
        && m_zapPathSet.contains(sourceModel()->data(idx, FileSystemModel::FilePathRole).toString()))
        return true;
    const QString name = sourceModel()->data(idx, FileSystemModel::FileNameRole).toString();
    for (const QRegularExpression &re : m_zapRegexes) {
        if (re.match(name).hasMatch())
            return true;
    }
    return false;
}

int SearchProxyModel::zappedCount() const
{
    if (!sourceModel() || (m_zapRegexes.isEmpty() && m_zapPathSet.isEmpty()))
        return 0;
    int n = 0;
    const int rows = sourceModel()->rowCount();
    for (int r = 0; r < rows; ++r)
        n += isZapped(sourceModel()->index(r, 0)) ? 1 : 0;
    return n;
}

void SearchProxyModel::setZapPatterns(const QStringList &patterns)
{
    if (m_zapPatterns == patterns)
        return;
#if QT_VERSION >= QT_VERSION_CHECK(6, 9, 0)
    beginFilterChange();
#endif
    m_zapPatterns = patterns;
    m_zapRegexes.clear();
    for (const QString &p : patterns) {
        const QString trimmed = p.trimmed();
        if (!trimmed.isEmpty())
            m_zapRegexes.append(QRegularExpression(QRegularExpression::wildcardToRegularExpression(trimmed),
                                                   QRegularExpression::CaseInsensitiveOption));
    }
#if QT_VERSION >= QT_VERSION_CHECK(6, 9, 0)
    endFilterChange(QSortFilterProxyModel::Direction::Rows);
#else
    invalidateFilter();
#endif
    emit zapChanged();
    emit countChanged();
}

void SearchProxyModel::setZapPaths(const QStringList &paths)
{
    if (m_zapPaths == paths)
        return;
#if QT_VERSION >= QT_VERSION_CHECK(6, 9, 0)
    beginFilterChange();
    m_zapPaths = paths;
    m_zapPathSet = QSet<QString>(paths.cbegin(), paths.cend());
    endFilterChange(QSortFilterProxyModel::Direction::Rows);
#else
    m_zapPaths = paths;
    m_zapPathSet = QSet<QString>(paths.cbegin(), paths.cend());
    invalidateFilter();
#endif
    emit zapChanged();
    emit countChanged();
}

void SearchProxyModel::setZapRevealed(bool revealed)
{
    if (m_zapRevealed == revealed)
        return;
#if QT_VERSION >= QT_VERSION_CHECK(6, 9, 0)
    beginFilterChange();
    m_zapRevealed = revealed;
    endFilterChange(QSortFilterProxyModel::Direction::Rows);
#else
    m_zapRevealed = revealed;
    invalidateFilter();
#endif
    emit zapChanged();
    emit countChanged();
}

bool SearchProxyModel::filterAcceptsRow(int sourceRow, const QModelIndex &sourceParent) const
{
    QModelIndex idx = sourceModel()->index(sourceRow, 0, sourceParent);
    if (!m_zapRevealed && isZapped(idx))
        return false;
    if (!searchActive()) return true;

    QString name = sourceModel()->data(idx, FileSystemModel::FileNameRole).toString();

    if (!m_searchQuery.isEmpty() && !matchesText(name))
        return false;
    if (!m_fileTypeFilter.isEmpty() && !matchesType(idx))
        return false;
    if (!m_dateFilter.isEmpty() && !matchesDate(idx))
        return false;
    if (!m_sizeFilter.isEmpty() && !matchesSize(idx))
        return false;

    return true;
}

bool SearchProxyModel::matchesText(const QString &fileName) const
{
    if (m_isGlob)
        return m_regex.match(fileName).hasMatch();
    return fileName.contains(m_searchQuery, Qt::CaseInsensitive);
}

bool SearchProxyModel::matchesSingleType(const QString &type, bool isDirectory,
                                          const QString &mime, const QString &filePath) const
{
    if (type == "folders")
        return isDirectory;
    if (isDirectory) return false;
    if (type == "documents")
        return mime.startsWith("text/") || mime == "application/pdf"
               || mime.startsWith("application/vnd.oasis") || mime.startsWith("application/msword")
               || mime.startsWith("application/vnd.openxmlformats");
    if (type == "images")
        return mime.startsWith("image/");
    if (type == "audio")
        return mime.startsWith("audio/");
    if (type == "video")
        return mime.startsWith("video/");
    if (type == "code") {
        static const QStringList codeExts = {
            "cpp", "h", "hpp", "c", "cc", "cxx", "py", "js", "ts", "jsx", "tsx",
            "rs", "go", "java", "kt", "swift", "rb", "php", "cs", "sh", "bash",
            "zsh", "fish", "lua", "zig", "nim", "ml", "hs", "el", "clj", "scala",
            "qml", "cmake", "toml", "yaml", "yml", "json", "xml", "html", "css",
            "scss", "less", "sql", "md", "rst", "tex",
        };
        QFileInfo info(filePath);
        return codeExts.contains(info.suffix().toLower());
    }
    return true;
}

bool SearchProxyModel::matchesType(const QModelIndex &sourceIndex) const
{
    bool isDirectory = sourceModel()->data(sourceIndex, FileSystemModel::IsDirRole).toBool();
    QString fp = sourceModel()->data(sourceIndex, FileSystemModel::FilePathRole).toString();
    // Extension only: the default mode opens and reads every ambiguous file,
    // per row, on the GUI thread (seconds of freeze in /usr/bin).
    QMimeDatabase db;
    QString mime = db.mimeTypeForFile(fp, QMimeDatabase::MatchExtension).name();

    // Support comma-separated type filters (OR'd)
    const auto types = m_fileTypeFilter.split(',', Qt::SkipEmptyParts);
    for (const auto &type : types) {
        if (matchesSingleType(type.trimmed(), isDirectory, mime, fp))
            return true;
    }
    return false;
}

bool SearchProxyModel::matchesDate(const QModelIndex &sourceIndex) const
{
    QDateTime modified = sourceModel()->data(sourceIndex, FileSystemModel::FileModifiedRole).toDateTime();
    if (!modified.isValid()) return false;

    QDateTime now = QDateTime::currentDateTime();
    if (m_dateFilter == "today")
        return modified.date() == now.date();
    if (m_dateFilter == "week")
        return modified.daysTo(now) <= 7;
    if (m_dateFilter == "month")
        return modified.daysTo(now) <= 30;
    if (m_dateFilter == "year")
        return modified.daysTo(now) <= 365;
    return true;
}

bool SearchProxyModel::matchesSize(const QModelIndex &sourceIndex) const
{
    bool dir = sourceModel()->data(sourceIndex, FileSystemModel::IsDirRole).toBool();
    if (dir) return true;

    qint64 size = sourceModel()->data(sourceIndex, FileSystemModel::FileSizeRole).toLongLong();

    if (m_sizeFilter == "tiny")    return size < 10 * 1024;
    if (m_sizeFilter == "small")   return size < 1024 * 1024;
    if (m_sizeFilter == "medium")  return size < 100 * 1024 * 1024;
    if (m_sizeFilter == "large")   return size < 1024LL * 1024 * 1024;
    if (m_sizeFilter == "huge")    return size >= 1024LL * 1024 * 1024;
    return true;
}

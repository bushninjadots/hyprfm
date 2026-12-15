#pragma once

#include <QSortFilterProxyModel>
#include <QRegularExpression>
#include <QSet>

class SearchProxyModel : public QSortFilterProxyModel
{
    Q_OBJECT
    Q_PROPERTY(QString searchQuery READ searchQuery WRITE setSearchQuery NOTIFY searchQueryChanged)
    Q_PROPERTY(QString fileTypeFilter READ fileTypeFilter WRITE setFileTypeFilter NOTIFY fileTypeFilterChanged)
    Q_PROPERTY(QString dateFilter READ dateFilter WRITE setDateFilter NOTIFY dateFilterChanged)
    Q_PROPERTY(QString sizeFilter READ sizeFilter WRITE setSizeFilter NOTIFY sizeFilterChanged)
    Q_PROPERTY(bool searchActive READ searchActive NOTIFY searchActiveChanged)
    // rowCount() is not a property, so QML bindings never re-evaluate when
    // results arrive; bind to this instead.
    Q_PROPERTY(int count READ count NOTIFY countChanged)
    // Zen Boosts "zap", for search results (the folder listing filters in
    // FileSystemModel). Applies whether or not a search is active.
    Q_PROPERTY(QStringList zapPatterns READ zapPatterns WRITE setZapPatterns NOTIFY zapChanged)
    Q_PROPERTY(QStringList zapPaths READ zapPaths WRITE setZapPaths NOTIFY zapChanged)
    Q_PROPERTY(bool zapRevealed READ zapRevealed WRITE setZapRevealed NOTIFY zapChanged)
    Q_PROPERTY(int zappedCount READ zappedCount NOTIFY countChanged)

public:
    explicit SearchProxyModel(QObject *parent = nullptr);

    QString searchQuery() const;
    void setSearchQuery(const QString &query);

    QString fileTypeFilter() const;
    void setFileTypeFilter(const QString &filter);

    QString dateFilter() const;
    void setDateFilter(const QString &filter);

    QString sizeFilter() const;
    void setSizeFilter(const QString &filter);

    bool searchActive() const;
    bool isGlobPattern() const;
    int count() const { return rowCount(); }

    QStringList zapPatterns() const { return m_zapPatterns; }
    void setZapPatterns(const QStringList &patterns);
    QStringList zapPaths() const { return m_zapPaths; }
    void setZapPaths(const QStringList &paths);
    bool zapRevealed() const { return m_zapRevealed; }
    void setZapRevealed(bool revealed);
    int zappedCount() const;

    Q_INVOKABLE void clearSearch();
    Q_INVOKABLE void switchSourceModel(QAbstractItemModel *model);
    Q_INVOKABLE QString filePath(int row) const;
    Q_INVOKABLE bool isDir(int row) const;
    Q_INVOKABLE QString fileName(int row) const;

signals:
    void searchQueryChanged();
    void fileTypeFilterChanged();
    void dateFilterChanged();
    void sizeFilterChanged();
    void searchActiveChanged();
    void countChanged();
    void zapChanged();

protected:
    bool filterAcceptsRow(int sourceRow, const QModelIndex &sourceParent) const override;

private:
    bool matchesText(const QString &fileName) const;
    bool matchesType(const QModelIndex &sourceIndex) const;
    bool matchesSingleType(const QString &type, bool isDirectory,
                           const QString &mime, const QString &filePath) const;
    bool matchesDate(const QModelIndex &sourceIndex) const;
    bool matchesSize(const QModelIndex &sourceIndex) const;

    QString m_searchQuery;
    QString m_fileTypeFilter;
    QString m_dateFilter;
    QString m_sizeFilter;
    QRegularExpression m_regex;
    bool m_isGlob = false;
    bool isZapped(const QModelIndex &sourceIndex) const;
    QStringList m_zapPatterns;
    QList<QRegularExpression> m_zapRegexes;
    QStringList m_zapPaths;
    QSet<QString> m_zapPathSet;
    bool m_zapRevealed = false;
};

#pragma once
#include <QMap>
#include <QObject>
#include <QString>
#include <QVariantMap>

// Zen Boosts: per-folder look and view settings, kept in
// ~/.config/hyprfm/boosts.json (never in the user's folders). A Boost
// applies to its folder and every subfolder, unless it is "this folder
// only"; the nearest Boosted ancestor wins.
class BoostStore : public QObject
{
    Q_OBJECT
    Q_PROPERTY(int revision READ revision NOTIFY boostsChanged)

public:
    explicit BoostStore(const QString &filePath, QObject *parent = nullptr);

    int revision() const { return m_revision; }

    // The Boost stored for exactly this folder (empty map when none).
    Q_INVOKABLE QVariantMap boostFor(const QString &path) const;
    // The Boost in effect in this folder, with "source" naming the folder that
    // owns it. Picked zap paths only count in their own folder.
    Q_INVOKABLE QVariantMap effectiveBoost(const QString &path) const;
    Q_INVOKABLE bool hasBoost(const QString &path) const;
    Q_INVOKABLE void setBoost(const QString &path, const QVariantMap &boost);
    // Sections: colours, text, layout, scheme, focus, zap.
    Q_INVOKABLE void resetSection(const QString &path, const QString &section);
    Q_INVOKABLE void removeBoost(const QString &path);
    // A folder HyprFM renamed or moved: its Boost, the Boosts below it and
    // picked zap paths under it follow.
    Q_INVOKABLE void renamePath(const QString &from, const QString &to);

    static QString normalizedPath(const QString &path);

signals:
    void boostsChanged();

private:
    void load();
    void save() const;
    void changed();
    static QVariantMap sanitized(const QVariantMap &boost);
    static QString parentOf(const QString &path);
    static QString normalizedZapPath(const QString &path);
    static QString normalizedPathNoResolve(const QString &path);

    QString m_filePath;
    QMap<QString, QVariantMap> m_boosts;
    int m_revision = 0;
    bool m_readOnly = false;   // an unusable file could not be set aside
};

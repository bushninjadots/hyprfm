#pragma once
#include <QHash>
#include <QVariantMap>
#include <QObject>
#include <QColor>
#include <QMap>
#include <QDateTime>
#include <QFileSystemWatcher>
#include <QStandardPaths>
#include <QSet>
#include <QVariantList>

class ThemeLoader : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QColor base READ base NOTIFY themeChanged)
    Q_PROPERTY(QColor mantle READ mantle NOTIFY themeChanged)
    Q_PROPERTY(QColor crust READ crust NOTIFY themeChanged)
    Q_PROPERTY(QColor surface READ surface NOTIFY themeChanged)
    Q_PROPERTY(QColor overlay READ overlay NOTIFY themeChanged)
    Q_PROPERTY(QColor text READ text NOTIFY themeChanged)
    Q_PROPERTY(QColor subtext READ subtext NOTIFY themeChanged)
    Q_PROPERTY(QColor muted READ muted NOTIFY themeChanged)
    Q_PROPERTY(QColor accent READ accent NOTIFY themeChanged)
    Q_PROPERTY(QColor success READ success NOTIFY themeChanged)
    Q_PROPERTY(QColor warning READ warning NOTIFY themeChanged)
    Q_PROPERTY(QColor error READ error NOTIFY themeChanged)
    // The theme's 16 ANSI colours for the built-in terminal, empty when the
    // theme has none (the terminal keeps its default palette then).
    Q_PROPERTY(QVariantList terminalPalette READ terminalPalette NOTIFY themeChanged)
    // The optional [labels] palette: exactly eight colours for tag/status chips,
    // or empty so QML can derive slots from the terminal palette/accent.
    Q_PROPERTY(QVariantList labelPalette READ labelPalette NOTIFY themeChanged)
    // Bumped on every reload so QML bindings that call hasColor()/color() have
    // a property dependency; invokable calls alone are not tracked by QML.
    Q_PROPERTY(int themeRevision READ themeRevision NOTIFY themeChanged)

public:
    explicit ThemeLoader(QObject *parent = nullptr);
    void loadTheme(const QString &nameOrPath, const QStringList &themesDirs);
    // Invokable so QML can guard on an optional key before reading it: color()
    // falls back to Mocha and finally magenta, which is wrong on light themes.
    Q_INVOKABLE QColor color(const QString &name) const;
    // True only when the active theme file declared the key with a valid colour.
    // A key that only exists in the built-in defaults is not "declared".
    Q_INVOKABLE bool hasColor(const QString &name) const;
    // The 12 base roles of another theme (by name or path, looked up in the
    // dirs the active theme came from), for a Zen Boost's light/dark choice.
    // Empty when it can't be found. Cached; the active theme is untouched.
    Q_INVOKABLE QVariantMap paletteFor(const QString &nameOrPath) const;
    // The "pywal" theme name reads the palette wal writes on every run.
    static QString pywalColorsPath()
    {
        return QStandardPaths::writableLocation(QStandardPaths::GenericCacheLocation)
            + QStringLiteral("/wal/colors.json");
    }
    QColor base() const { return color("base"); }
    QColor mantle() const { return color("mantle"); }
    QColor crust() const { return color("crust"); }
    QColor surface() const { return color("surface"); }
    QColor overlay() const { return color("overlay"); }
    QColor text() const { return color("text"); }
    QColor subtext() const { return color("subtext"); }
    QColor muted() const { return color("muted"); }
    QColor accent() const { return color("accent"); }
    QColor success() const { return color("success"); }
    QColor warning() const { return color("warning"); }
    QColor error() const { return color("error"); }
    QVariantList terminalPalette() const { return m_terminalPalette; }
    QVariantList labelPalette() const { return m_labelPalette; }
    int themeRevision() const { return m_revision; }
signals:
    void themeChanged();
private:
    void applyThemeFile(const QString &filePath);
    void applyPywalFile(const QString &filePath);
    void watchThemeFile(const QString &filePath);
    void resetToDefaults();
    void finishLoad();

    QMap<QString, QColor> m_colors;
    QSet<QString> m_declared;
    QVariantList m_terminalPalette;
    QVariantList m_labelPalette;
    int m_revision = 0;
    QFileSystemWatcher m_watcher;
    QString m_watchedPath;
    QStringList m_themesDirs;
    mutable QHash<QString, QVariantMap> m_paletteCache;
    QDateTime m_watchedModified;
    static QMap<QString, QColor> s_defaults;
};

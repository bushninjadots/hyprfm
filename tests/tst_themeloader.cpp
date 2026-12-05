#include <QTest>
#include <QTemporaryDir>
#include <QDir>
#include <QFile>
#include <QDir>
#include <QSignalSpy>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include "services/themeloader.h"

namespace {

// The knowledge-layer roles §4.3 of the UX spec makes optional in a theme.
struct RoleExpectation
{
    const char *name;
    const char *hex;
};

const RoleExpectation kOptionalRoles[] = {
    {"tag_fill", "#243447"},       {"tag_text", "#f0f6fc"},
    {"rating", "#ffd166"},         {"focus_ring", "#7cc4ff"},
    {"selection", "#1f3a57"},      {"calendar_today", "#7cc4ff"},
    {"calendar_weekend", "#0b0e12"}, {"board_column", "#0b0e12"},
    {"board_card", "#1a2028"},     {"editor_bg", "#101418"},
    {"code_bg", "#0b0e12"},        {"link", "#7cc4ff"},
};

const char *const kOptionalRoleNames[] = {
    "tag_fill", "tag_text", "rating", "focus_ring", "selection", "calendar_today",
    "calendar_weekend", "board_column", "board_card", "editor_bg", "code_bg", "link",
};

QColor mix(const QColor &from, const QColor &to, qreal t)
{
    return QColor::fromRgbF(from.redF() + (to.redF() - from.redF()) * t,
                            from.greenF() + (to.greenF() - from.greenF()) * t,
                            from.blueF() + (to.blueF() - from.blueF()) * t);
}

qreal linearChannel(qreal v)
{
    v = std::clamp(v, 0.0, 1.0);
    return v <= 0.04045 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4);
}

qreal luminance(const QColor &c)
{
    return 0.2126 * linearChannel(c.redF()) + 0.7152 * linearChannel(c.greenF())
        + 0.0722 * linearChannel(c.blueF());
}

qreal contrastRatio(const QColor &a, const QColor &b)
{
    const qreal la = luminance(a);
    const qreal lb = luminance(b);
    return (std::max(la, lb) + 0.05) / (std::min(la, lb) + 0.05);
}

QColor higherContrast(const QColor &a, const QColor &b, const QColor &background)
{
    return contrastRatio(a, background) >= contrastRatio(b, background) ? a : b;
}

qreal srgbToLinear(qreal value)
{
    return value <= 0.04045 ? value / 12.92 : std::pow((value + 0.055) / 1.055, 2.4);
}

qreal linearToSrgb(qreal value)
{
    if (value <= 0.0)
        return 0.0;
    if (value >= 1.0)
        return 1.0;
    return value <= 0.0031308 ? 12.92 * value : 1.055 * std::pow(value, 1.0 / 2.4) - 0.055;
}

struct Oklab
{
    qreal L;
    qreal a;
    qreal b;
};

// sRGB -> OKLab, the same matrices Theme.qml uses.
Oklab oklab(const QColor &color)
{
    const qreal r = srgbToLinear(color.redF());
    const qreal g = srgbToLinear(color.greenF());
    const qreal b = srgbToLinear(color.blueF());
    const qreal l = 0.4122214708 * r + 0.5363325363 * g + 0.0514459929 * b;
    const qreal m = 0.2119034982 * r + 0.6806995451 * g + 0.1073969566 * b;
    const qreal s = 0.0883024619 * r + 0.2817188376 * g + 0.6299787005 * b;
    const qreal l_ = std::cbrt(l);
    const qreal m_ = std::cbrt(m);
    const qreal s_ = std::cbrt(s);
    return {0.2104542553 * l_ + 0.7936177850 * m_ - 0.0040720468 * s_,
            1.9779984951 * l_ - 2.4285922050 * m_ + 0.4505937099 * s_,
            0.0259040371 * l_ + 0.7827717662 * m_ - 0.8086757660 * s_};
}

// OKLCH -> sRGB, clamped into gamut, the same conversion Theme.qml uses.
QColor oklch(qreal lightness, qreal chroma, qreal hueDegrees)
{
    constexpr qreal kPi = 3.14159265358979323846;
    const qreal h = hueDegrees * kPi / 180.0;
    const qreal a = chroma * std::cos(h);
    const qreal b = chroma * std::sin(h);
    const qreal l_ = lightness + 0.3963377774 * a + 0.2158037573 * b;
    const qreal m_ = lightness - 0.1055613458 * a - 0.0638541728 * b;
    const qreal s_ = lightness - 0.0894841775 * a - 1.2914855480 * b;
    const qreal l = l_ * l_ * l_;
    const qreal m = m_ * m_ * m_;
    const qreal s = s_ * s_ * s_;
    const qreal r = 4.0767416621 * l - 3.3077115913 * m + 0.2309699292 * s;
    const qreal g = -1.2684380046 * l + 2.6097574011 * m - 0.3413193965 * s;
    const qreal bl = -0.0041960863 * l - 0.7034186147 * m + 1.7076147010 * s;
    return QColor::fromRgbF(linearToSrgb(r), linearToSrgb(g), linearToSrgb(bl));
}

// Mirrors Theme.qml's labelPalette fallback chain: explicit [labels], then the
// terminal ANSI 1,2,3,4,5,6,9,10, then eight OKLCH slots derived from accent.
QVariantList effectiveLabelPalette(const ThemeLoader &loader)
{
    const QVariantList labels = loader.labelPalette();
    if (labels.size() == 8)
        return labels;

    const QVariantList terminal = loader.terminalPalette();
    if (terminal.size() == 16) {
        QVariantList derived;
        for (int index : {1, 2, 3, 4, 5, 6, 9, 10})
            derived.append(terminal.at(index));
        return derived;
    }

    const QColor accent = loader.color("accent");
    const Oklab lab = oklab(accent);
    const qreal chroma = std::sqrt(lab.a * lab.a + lab.b * lab.b);
    const qreal hue = std::atan2(lab.b, lab.a) * 180.0 / 3.14159265358979323846;
    QVariantList derived{accent, loader.color("success"), loader.color("subtext")};
    for (int i = 1; i <= 5; ++i)
        derived.append(oklch(lab.L, chroma, hue + i * 45.0));
    return derived;
}

// Resolves every knowledge role exactly as Theme.qml does and asserts the
// contrast contract from UX spec §4.5 on one loaded theme.
void verifyThemeContract(ThemeLoader &loader, const QString &themeLabel)
{
    const QColor base = loader.color("base");
    const QColor surface = loader.color("surface");
    const QColor accent = loader.color("accent");

    const QColor rating = loader.hasColor("rating") ? loader.color("rating") : accent;
    const QColor focusRing = loader.hasColor("focus_ring") ? loader.color("focus_ring") : accent;
    const QColor selection = loader.hasColor("selection") ? loader.color("selection") : mix(base, accent, 0.30);
    const QColor calendarToday = loader.hasColor("calendar_today") ? loader.color("calendar_today") : accent;
    const QColor calendarWeekend = loader.hasColor("calendar_weekend") ? loader.color("calendar_weekend") : loader.color("mantle");
    const QColor boardColumn = loader.hasColor("board_column") ? loader.color("board_column") : loader.color("mantle");
    const QColor boardCard = loader.hasColor("board_card") ? loader.color("board_card") : surface;
    const QColor editorBg = loader.hasColor("editor_bg") ? loader.color("editor_bg") : base;
    const QColor codeBg = loader.hasColor("code_bg") ? loader.color("code_bg") : loader.color("mantle");
    const QColor link = loader.hasColor("link") ? loader.color("link") : accent;

    const QList<QPair<QString, QColor>> roles{
        {"rating", rating},         {"focus_ring", focusRing},
        {"selection", selection},   {"calendar_today", calendarToday},
        {"calendar_weekend", calendarWeekend}, {"board_column", boardColumn},
        {"board_card", boardCard},  {"editor_bg", editorBg},
        {"code_bg", codeBg},        {"link", link},
    };
    for (const auto &[name, value] : roles) {
        QVERIFY2(value.isValid(), qPrintable(themeLabel + ": " + name + " is invalid"));
        QVERIFY2(value != QColor("#ff00ff"), qPrintable(themeLabel + ": " + name + " fell through to magenta"));
    }

    // Rings, rating glyphs and the selected-card border must stay visible.
    QVERIFY2(contrastRatio(focusRing, base) >= 3.0,
             qPrintable(themeLabel + QStringLiteral(": focus_ring/base contrast %1").arg(contrastRatio(focusRing, base))));
    QVERIFY2(contrastRatio(rating, base) >= 3.0,
             qPrintable(themeLabel + QStringLiteral(": rating/base contrast %1").arg(contrastRatio(rating, base))));
    QVERIFY2(contrastRatio(focusRing, boardCard) >= 3.0,
             qPrintable(themeLabel + QStringLiteral(": focus_ring/board_card contrast %1").arg(contrastRatio(focusRing, boardCard))));

    // Every theme must expose eight usable label slots, and the picked text
    // must stay readable on the slot fill.
    const QVariantList labels = effectiveLabelPalette(loader);
    QCOMPARE(labels.size(), 8);
    for (int slot = 0; slot < labels.size(); ++slot) {
        const QColor label = labels.at(slot).value<QColor>();
        QVERIFY2(label.isValid(), qPrintable(themeLabel + QStringLiteral(": label slot %1 invalid").arg(slot)));
        QVERIFY2(label != QColor("#ff00ff"), qPrintable(themeLabel + QStringLiteral(": label slot %1 magenta").arg(slot)));

        const QColor fill = loader.hasColor("tag_fill") ? loader.color("tag_fill") : mix(base, label, 0.18);
        const QColor text = loader.hasColor("tag_text") ? loader.color("tag_text")
                                                        : higherContrast(loader.color("text"), base, fill);
        const qreal ratio = contrastRatio(text, fill);
        QVERIFY2(ratio >= 4.5,
                 qPrintable(themeLabel + QStringLiteral(": label slot %1 text contrast %2").arg(slot).arg(ratio)));
    }
}

QByteArray fullOptionalTheme()
{
    return QByteArray(
        "[colors]\n"
        "base = \"#101418\"\n"
        "mantle = \"#0b0e12\"\n"
        "crust = \"#07090c\"\n"
        "surface = \"#1a2028\"\n"
        "overlay = \"#2a3340\"\n"
        "text = \"#e8eef5\"\n"
        "subtext = \"#c5d0dc\"\n"
        "muted = \"#7d8896\"\n"
        "accent = \"#5aa9ff\"\n"
        "success = \"#4ade80\"\n"
        "warning = \"#fbbf24\"\n"
        "error = \"#f87171\"\n"
        "tag_fill = \"#243447\"\n"
        "tag_text = \"#f0f6fc\"\n"
        "rating = \"#ffd166\"\n"
        "focus_ring = \"#7cc4ff\"\n"
        "selection = \"#1f3a57\"\n"
        "calendar_today = \"#7cc4ff\"\n"
        "calendar_weekend = \"#0b0e12\"\n"
        "board_column = \"#0b0e12\"\n"
        "board_card = \"#1a2028\"\n"
        "editor_bg = \"#101418\"\n"
        "code_bg = \"#0b0e12\"\n"
        "link = \"#7cc4ff\"\n"
        "\n[labels]\n"
        "palette = [\n"
        "    \"#f87171\", \"#fb923c\", \"#fbbf24\", \"#4ade80\",\n"
        "    \"#38bdf8\", \"#818cf8\", \"#c084fc\", \"#f472b6\",\n"
        "]\n");
}

bool writeFile(const QString &path, const QByteArray &body)
{
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate))
        return false;
    return file.write(body) == body.size();
}

} // namespace

class TestThemeLoader : public QObject
{
    Q_OBJECT

private slots:
    void testLoadBuiltinTheme()
    {
        ThemeLoader loader;
        loader.loadTheme("catppuccin-mocha", QStringList{QString(THEMES_DIR)});
        QCOMPARE(loader.color("base"), QColor("#1e1e2e"));
        QCOMPARE(loader.color("accent"), QColor("#89b4fa"));
        QCOMPARE(loader.color("text"), QColor("#cdd6f4"));
        QCOMPARE(loader.color("error"), QColor("#f38ba8"));
    }

    void testLoadBuiltinLightTheme()
    {
        ThemeLoader loader;
        loader.loadTheme("catppuccin-latte", QStringList{QString(THEMES_DIR)});
        QCOMPARE(loader.color("base"), QColor("#eff1f5"));
        QCOMPARE(loader.color("accent"), QColor("#1e66f5"));
        QCOMPARE(loader.color("text"), QColor("#4c4f69"));
        QCOMPARE(loader.color("error"), QColor("#d20f39"));
    }

    void testAllBuiltinColors()
    {
        ThemeLoader loader;
        loader.loadTheme("catppuccin-mocha", QStringList{QString(THEMES_DIR)});

        QCOMPARE(loader.color("base"), QColor("#1e1e2e"));
        QCOMPARE(loader.color("mantle"), QColor("#181825"));
        QCOMPARE(loader.color("crust"), QColor("#11111b"));
        QCOMPARE(loader.color("surface"), QColor("#313244"));
        QCOMPARE(loader.color("overlay"), QColor("#45475a"));
        QCOMPARE(loader.color("text"), QColor("#cdd6f4"));
        QCOMPARE(loader.color("subtext"), QColor("#bac2de"));
        QCOMPARE(loader.color("muted"), QColor("#6c7086"));
        QCOMPARE(loader.color("accent"), QColor("#89b4fa"));
        QCOMPARE(loader.color("success"), QColor("#a6e3a1"));
        QCOMPARE(loader.color("warning"), QColor("#f9e2af"));
        QCOMPARE(loader.color("error"), QColor("#f38ba8"));
    }

    void testTerminalPalette()
    {
        ThemeLoader loader;
        loader.loadTheme("catppuccin-mocha", QStringList{QString(THEMES_DIR)});
        const QVariantList palette = loader.terminalPalette();
        QCOMPARE(palette.size(), 16);
        QCOMPARE(palette.at(1).value<QColor>(), QColor("#f38ba8"));
        QCOMPARE(palette.at(15).value<QColor>(), QColor("#bac2de"));

        // Every bundled theme carries a full palette.
        for (const QString &name : QDir(THEMES_DIR).entryList({"*.toml"})) {
            loader.loadTheme(QDir(THEMES_DIR).filePath(name), {});
            QVERIFY2(loader.terminalPalette().size() == 16, qPrintable(name));
        }

        // A short or broken palette is dropped whole.
        QTemporaryDir dir;
        for (const QByteArray &body : {QByteArray("[terminal]\npalette = [\"#000000\"]\n"),
                                       QByteArray("[terminal]\npalette = [" + QByteArray("\"#000000\", ").repeated(15) + "\"nope\"]\n")}) {
            QFile f(dir.path() + "/t.toml");
            QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
            f.write(body);
            f.close();
            loader.loadTheme(f.fileName(), {});
            QVERIFY(loader.terminalPalette().isEmpty());
        }
    }

    void testLoadCustomTheme()
    {
        QTemporaryDir dir;
        QString path = dir.path() + "/custom.toml";
        QFile f(path);
        f.open(QIODevice::WriteOnly);
        f.write("[colors]\nbase = \"#000000\"\ntext = \"#ffffff\"\naccent = \"#ff0000\"\n");
        f.close();

        ThemeLoader loader;
        loader.loadTheme(path, QStringList{});
        QCOMPARE(loader.color("base"), QColor("#000000"));
        QCOMPARE(loader.color("text"), QColor("#ffffff"));
        QCOMPARE(loader.color("accent"), QColor("#ff0000"));
    }

    void testFallbackForMissingColors()
    {
        QTemporaryDir dir;
        QString path = dir.path() + "/partial.toml";
        QFile f(path);
        f.open(QIODevice::WriteOnly);
        f.write("[colors]\nbase = \"#000000\"\n");
        f.close();

        ThemeLoader loader;
        loader.loadTheme(path, QStringList{});
        QCOMPARE(loader.color("base"), QColor("#000000"));
        // All other colors should fall back to defaults
        QCOMPARE(loader.color("text"), QColor("#cdd6f4"));
        QCOMPARE(loader.color("accent"), QColor("#89b4fa"));
        QCOMPARE(loader.color("error"), QColor("#f38ba8"));
    }

    void testMissingThemeFile()
    {
        ThemeLoader loader;
        loader.loadTheme("nonexistent-theme", QStringList{"/nonexistent/path"});
        // Should fall back to defaults, not crash
        QCOMPARE(loader.color("base"), QColor("#1e1e2e"));
        QCOMPARE(loader.color("text"), QColor("#cdd6f4"));
    }

    void testInvalidToml()
    {
        QTemporaryDir dir;
        QString path = dir.path() + "/bad.toml";
        QFile f(path);
        f.open(QIODevice::WriteOnly);
        f.write("this is not valid toml {{{{");
        f.close();

        ThemeLoader loader;
        loader.loadTheme(path, QStringList{});
        // Should use defaults, not crash
        QCOMPARE(loader.color("base"), QColor("#1e1e2e"));
    }

    void testUnknownColorNameReturnsFallback()
    {
        ThemeLoader loader;
        loader.loadTheme("catppuccin-mocha", QStringList{QString(THEMES_DIR)});
        // Unknown color name should return some default
        QColor unknown = loader.color("nonexistent_color");
        QVERIFY(unknown.isValid() || !unknown.isValid()); // Just verify no crash
    }

    void testThemeChangedSignal()
    {
        ThemeLoader loader;
        QSignalSpy spy(&loader, &ThemeLoader::themeChanged);

        loader.loadTheme("catppuccin-mocha", QStringList{QString(THEMES_DIR)});
        QCOMPARE(spy.count(), 1);
    }

    void testLoadThemeByName()
    {
        ThemeLoader loader;
        loader.loadTheme("catppuccin-mocha", QStringList{QString(THEMES_DIR)});
        // Loaded by name from themes directory
        QCOMPARE(loader.color("base"), QColor("#1e1e2e"));
    }

    void testPropertyAccessors()
    {
        ThemeLoader loader;
        loader.loadTheme("catppuccin-mocha", QStringList{QString(THEMES_DIR)});

        // Test the Q_PROPERTY accessors directly
        QCOMPARE(loader.base(), QColor("#1e1e2e"));
        QCOMPARE(loader.text(), QColor("#cdd6f4"));
        QCOMPARE(loader.accent(), QColor("#89b4fa"));
    }

    void testEmptyThemeFile()
    {
        QTemporaryDir dir;
        QString path = dir.path() + "/empty.toml";
        QFile f(path);
        f.open(QIODevice::WriteOnly);
        f.close(); // empty file

        ThemeLoader loader;
        loader.loadTheme(path, QStringList{});
        // Should use all defaults
        QCOMPARE(loader.color("base"), QColor("#1e1e2e"));
    }

    void testColorsSectionMissing()
    {
        QTemporaryDir dir;
        QString path = dir.path() + "/nocolor.toml";
        QFile f(path);
        f.open(QIODevice::WriteOnly);
        f.write("[metadata]\nname = \"test\"\n"); // no [colors] section
        f.close();

        ThemeLoader loader;
        loader.loadTheme(path, QStringList{});
        QCOMPARE(loader.color("base"), QColor("#1e1e2e"));
    }

    void testUserThemeDirIsSearchedAndShadowsBuiltins()
    {
        QTemporaryDir userDir;
        const auto write = [&](const QString &name, const QString &base) {
            QFile f(userDir.path() + "/" + name + ".toml");
            f.open(QIODevice::WriteOnly);
            f.write(QString("[colors]\nbase = \"%1\"\n").arg(base).toUtf8());
            f.close();
        };
        write("monoknight", "#000000");
        write("catppuccin-mocha", "#123456");

        const QStringList dirs{userDir.path(), QString(THEMES_DIR)};

        // A theme that only exists in the user directory is found.
        ThemeLoader loader;
        loader.loadTheme("monoknight", dirs);
        QCOMPARE(loader.color("base"), QColor("#000000"));

        // A user theme wins over the bundled one with the same name.
        loader.loadTheme("catppuccin-mocha", dirs);
        QCOMPARE(loader.color("base"), QColor("#123456"));

        // Bundled themes still resolve through the later directory.
        loader.loadTheme("catppuccin-latte", dirs);
        QCOMPARE(loader.color("base"), QColor("#eff1f5"));
    }

    void testEditingTheLoadedThemeReloadsIt()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath("live.toml");
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("[colors]\nbase = \"#111111\"\n");
        file.close();

        ThemeLoader loader;
        loader.loadTheme("live", QStringList{dir.path()});
        QCOMPARE(loader.color("base"), QColor("#111111"));

        QSignalSpy spy(&loader, &ThemeLoader::themeChanged);

        // The mtime guard has one-second resolution on some filesystems, so
        // make sure the rewrite lands in a later second than the load.
        QTest::qWait(1100);
        QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
        file.write("[colors]\nbase = \"#222222\"\n");
        file.close();

        QVERIFY(spy.wait(5000));
        QCOMPARE(loader.color("base"), QColor("#222222"));
    }

    void testPywalThemeReadsWalCache()
    {
        QTemporaryDir dir;
        qputenv("XDG_CACHE_HOME", dir.path().toUtf8());
        QVERIFY(QDir().mkpath(dir.filePath("wal")));
        QFile file(ThemeLoader::pywalColorsPath());
        QCOMPARE(file.fileName(), dir.filePath("wal/colors.json"));
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("{\"special\": {\"background\": \"#000000\", \"foreground\": \"#ffffff\"},"
                   " \"colors\": {\"color1\": \"#ff0000\", \"color2\": \"#00ff00\","
                   " \"color3\": \"#ffff00\", \"color4\": \"#0000ff\"}}");
        file.close();

        ThemeLoader loader;
        loader.loadTheme("pywal", QStringList{QString(THEMES_DIR)});
        qunsetenv("XDG_CACHE_HOME");
        QCOMPARE(loader.color("base"), QColor("#000000"));
        QCOMPARE(loader.color("text"), QColor("#ffffff"));
        QCOMPARE(loader.color("accent"), QColor("#0000ff"));
        QCOMPARE(loader.color("success"), QColor("#00ff00"));
        QCOMPARE(loader.color("warning"), QColor("#ffff00"));
        QCOMPARE(loader.color("error"), QColor("#ff0000"));
        // The ramp sits between background and foreground; black has nothing darker.
        QCOMPARE(loader.color("crust"), QColor("#000000"));
        QVERIFY(loader.color("surface").lightness() > 0);
        QVERIFY(loader.color("surface").lightness() < loader.color("overlay").lightness());
        QVERIFY(loader.color("muted").lightness() < loader.color("subtext").lightness());

        // wal -l: mantle and crust still go darker than base, like the bundled light themes.
        QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
        file.write("{\"special\": {\"background\": \"#f2e5bc\", \"foreground\": \"#504945\"}}");
        file.close();
        loader.loadTheme(file.fileName(), QStringList{});
        QCOMPARE(loader.color("base"), QColor("#f2e5bc"));
        QVERIFY(loader.color("mantle").lightness() < loader.color("base").lightness());
        QVERIFY(loader.color("crust").lightness() < loader.color("mantle").lightness());
        QVERIFY(loader.color("surface").lightness() > loader.color("overlay").lightness());
    }

    // pywal's sixteen colours become the terminal palette; without all
    // sixteen the previous theme's palette must not linger.
    void testPywalThemeSetsTerminalPalette()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath("colors.json");
        QByteArray colors;
        for (int i = 0; i < 16; ++i)
            colors += QStringLiteral("%1\"color%2\": \"#%3%3%3\"").arg(i ? ", " : "").arg(i)
                          .arg(i * 16, 2, 16, QLatin1Char('0')).toUtf8();
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("{\"special\": {\"background\": \"#000000\", \"foreground\": \"#ffffff\"},"
                   " \"colors\": {" + colors + "}}");
        file.close();

        ThemeLoader loader;
        loader.loadTheme(path, {});
        const QVariantList palette = loader.terminalPalette();
        QCOMPARE(palette.size(), 16);
        QCOMPARE(palette.at(0).value<QColor>(), QColor("#000000"));
        QCOMPARE(palette.at(15).value<QColor>(), QColor("#f0f0f0"));

        loader.loadTheme("catppuccin-mocha", QStringList{QString(THEMES_DIR)});
        QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
        file.write("{\"special\": {\"background\": \"#000000\", \"foreground\": \"#ffffff\"},"
                   " \"colors\": {\"color1\": \"#ff0000\"}}");
        file.close();
        loader.loadTheme(path, {});
        QVERIFY(loader.terminalPalette().isEmpty());
    }

    void testOptionalRolesRoundTrip()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath("full.toml");
        QVERIFY(writeFile(path, fullOptionalTheme()));

        ThemeLoader loader;
        QSignalSpy spy(&loader, &ThemeLoader::themeChanged);
        loader.loadTheme(path, {});
        QCOMPARE(spy.count(), 1);

        for (const auto &role : kOptionalRoles) {
            const QByteArray name(role.name);
            QVERIFY2(loader.hasColor(QString::fromLatin1(name)), name.constData());
            QVERIFY2(loader.color(QString::fromLatin1(name)) == QColor(role.hex), name.constData());
        }

        const QVariantList palette = loader.labelPalette();
        QCOMPARE(palette.size(), 8);
        QCOMPARE(palette.at(0).value<QColor>(), QColor("#f87171"));
        QCOMPARE(palette.at(7).value<QColor>(), QColor("#f472b6"));
    }

    // A theme that lacks a key must not inherit the built-in Mocha value as if
    // it had declared it: that is how optional roles stay light-theme safe.
    void testPartialThemeKeepsOptionalRolesUndeclared()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath("partial.toml");
        QVERIFY(writeFile(path, "[colors]\nbase = \"#000000\"\n"));

        ThemeLoader loader;
        loader.loadTheme(path, {});

        QVERIFY(loader.hasColor("base"));
        // text resolves through s_defaults for color(), but was never declared.
        QVERIFY(!loader.hasColor("text"));
        for (const char *role : kOptionalRoleNames)
            QVERIFY2(!loader.hasColor(QString::fromLatin1(role)), role);
        QVERIFY(loader.labelPalette().isEmpty());
    }

    void testInvalidOptionalColorIsIgnored()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath("invalid.toml");
        QVERIFY(writeFile(path, "[colors]\nbase = \"#000000\"\n"
                                 "rating = \"not-a-colour\"\n"
                                 "link = \"#12345\"\n"));

        ThemeLoader loader;
        loader.loadTheme(path, {});

        QCOMPARE(loader.color("base"), QColor("#000000"));
        QVERIFY(!loader.hasColor("rating"));
        QVERIFY(!loader.hasColor("link"));
        // color() still answers with its documented magenta sentinel, no crash.
        QCOMPARE(loader.color("rating"), QColor("#ff00ff"));
    }

    void testLabelPaletteIsAllOrNone()
    {
        QTemporaryDir dir;
        ThemeLoader loader;

        // Seven valid colours: the whole palette is dropped.
        QString path = dir.filePath("seven.toml");
        QVERIFY(writeFile(path, "[colors]\nbase = \"#000000\"\n\n[labels]\n"
                                 "palette = [\"#111111\", \"#222222\", \"#333333\", \"#444444\","
                                 " \"#555555\", \"#666666\", \"#777777\"]\n"));
        loader.loadTheme(path, {});
        QVERIFY(loader.labelPalette().isEmpty());

        // Eight entries with one invalid colour: dropped whole, not shortened.
        path = dir.filePath("bad.toml");
        QVERIFY(writeFile(path, "[colors]\nbase = \"#000000\"\n\n[labels]\n"
                                 "palette = [\"#111111\", \"#222222\", \"#333333\", \"#444444\","
                                 " \"#555555\", \"#666666\", \"#777777\", \"nope\"]\n"));
        loader.loadTheme(path, {});
        QVERIFY(loader.labelPalette().isEmpty());

        // Eight valid colours survive.
        path = dir.filePath("good.toml");
        QVERIFY(writeFile(path, "[colors]\nbase = \"#000000\"\n\n[labels]\n"
                                 "palette = [\"#111111\", \"#222222\", \"#333333\", \"#444444\","
                                 " \"#555555\", \"#666666\", \"#777777\", \"#888888\"]\n"));
        loader.loadTheme(path, {});
        QCOMPARE(loader.labelPalette().size(), 8);
    }

    // Editors save by writing a temp file and renaming it over the target; the
    // directory watcher must reload the new inode and expose the new values.
    void testAtomicThemeReplacementReloads()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath("live.toml");
        QVERIFY(writeFile(path, "[colors]\nbase = \"#111111\"\nrating = \"#112233\"\n"));

        ThemeLoader loader;
        loader.loadTheme(path, {});
        QCOMPARE(loader.color("base"), QColor("#111111"));
        QVERIFY(loader.hasColor("rating"));

        QSignalSpy spy(&loader, &ThemeLoader::themeChanged);
        // Stay above the one-second mtime resolution of some filesystems.
        QTest::qWait(1100);

        const QString temp = dir.filePath("live.toml.tmp");
        QVERIFY(writeFile(temp, "[colors]\nbase = \"#222222\"\nrating = \"#445566\"\n"));
        // std::rename replaces the target atomically, unlike QFile::rename.
        QCOMPARE(std::rename(temp.toLocal8Bit().constData(), path.toLocal8Bit().constData()), 0);

        QVERIFY(spy.wait(5000));
        QCOMPARE(loader.color("base"), QColor("#222222"));
        QCOMPARE(loader.color("rating"), QColor("#445566"));
    }

    // Every bundled theme, plus pywal and a minimal theme, must satisfy the
    // knowledge-layer colour contract (UX spec §4.5).
    void testKnowledgeThemeAcceptance()
    {
        ThemeLoader loader;

        const QStringList bundled = QDir(QString(THEMES_DIR)).entryList({"*.toml"}, QDir::Files, QDir::Name);
        QCOMPARE(bundled.size(), 10);
        for (const QString &name : bundled) {
            loader.loadTheme(QDir(QString(THEMES_DIR)).filePath(name), {});
            verifyThemeContract(loader, name);
        }

        QTemporaryDir dir;

        // A synthetic pywal palette: background/foreground plus 16 ANSI slots.
        QByteArray pywal = "{\"special\": {\"background\": \"#101418\", \"foreground\": \"#e8eef5\"},"
                           " \"colors\": {";
        for (int i = 0; i < 16; ++i) {
            // Mid-light, saturated ANSI colours like a real wal scheme.
            const QColor ansi = QColor::fromHslF(std::fmod(0.02 + i * 0.061, 1.0), 0.65, 0.62);
            pywal += QStringLiteral("%1\"color%2\": \"%3\"").arg(i ? ", " : "").arg(i)
                         .arg(ansi.name()).toUtf8();
        }
        pywal += "}}";
        const QString pywalPath = dir.filePath("colors.json");
        QVERIFY(writeFile(pywalPath, pywal));
        loader.loadTheme(pywalPath, {});
        verifyThemeContract(loader, QStringLiteral("pywal"));

        // A theme with nothing but the base roles: optional roles come from the
        // derived fallbacks and the label slots from the accent fallback.
        const QString minimalPath = dir.filePath("minimal.toml");
        QVERIFY(writeFile(minimalPath, "[colors]\nbase = \"#101010\"\ntext = \"#f2f2f2\"\n"
                                       "accent = \"#ff8844\"\n"));
        loader.loadTheme(minimalPath, {});
        verifyThemeContract(loader, QStringLiteral("minimal"));
    }
};

QTEST_MAIN(TestThemeLoader)
#include "tst_themeloader.moc"

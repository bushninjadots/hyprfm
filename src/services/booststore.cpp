#include "booststore.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSaveFile>
#include <QUrl>

#include <algorithm>
#include <cmath>

namespace {
// Numbers outside what the Boost panel offers (hand-edited boosts.json) are
// pulled back into its range.
QVariant clampedNumber(const QString &key, double d)
{
    if (key == QLatin1String("tintStrength"))
        return std::clamp(d, 0.1, 1.0);
    if (key == QLatin1String("textScale"))
        return std::clamp(d, 0.75, 1.5);
    // gridColumns
    return static_cast<int>(std::clamp(std::round(d), 1.0, 24.0));
}

const QStringList kStringKeys = {"tint", "borderColor", "fontFamily", "viewMode", "sortBy", "scheme"};
// Colour keys hold "#rrggbb" (or "#aarrggbb"), stored lower-case, or
// "@label0".."@label7": one of the theme's label colours, so the folder
// follows Matugen when the wallpaper changes.
const QStringList kColourKeys = {"tint", "borderColor"};
const QStringList kNumberKeys = {"tintStrength", "textScale", "gridColumns"};
const QStringList kBoolKeys = {"thisFolderOnly", "sortAscending", "focus"};
const QStringList kListKeys = {"zapPatterns", "zapPaths"};

QStringList sectionKeys(const QString &section)
{
    if (section == QLatin1String("colours"))
        return {"tint", "tintStrength", "borderColor"};
    if (section == QLatin1String("text"))
        return {"fontFamily", "textScale"};
    if (section == QLatin1String("layout"))
        return {"viewMode", "sortBy", "sortAscending", "gridColumns"};
    if (section == QLatin1String("scheme"))
        return {"scheme"};
    if (section == QLatin1String("focus"))
        return {"focus"};
    if (section == QLatin1String("zap"))
        return {"zapPatterns", "zapPaths"};
    return {};
}

bool isUri(const QString &path)
{
    return path.contains(QLatin1String("://"));
}

bool isUnder(const QString &path, const QString &root)
{
    return path == root || path.startsWith(root.endsWith('/') ? root : root + '/');
}

QString replacePrefix(const QString &path, const QString &from, const QString &to)
{
    return path == from ? to : to + path.mid(from.length());
}

} // namespace

BoostStore::BoostStore(const QString &filePath, QObject *parent)
    : QObject(parent)
    , m_filePath(filePath)
{
    load();
}

QString BoostStore::normalizedPath(const QString &path)
{
    QString p = path.trimmed();
    if (p.isEmpty())
        return p;
    if (p.startsWith(QLatin1String("file://")))
        p = QUrl(p).toLocalFile();
    if (isUri(p)) {
        while (p.endsWith('/') && !p.endsWith(QLatin1String("://")))
            p.chop(1);
        return p;
    }
    if (p == QLatin1String("~"))
        p = QDir::homePath();
    else if (p.startsWith(QLatin1String("~/")))
        p = QDir::homePath() + p.mid(1);
    p = QDir::cleanPath(p);
    const QString canonical = QFileInfo(p).canonicalFilePath();
    return canonical.isEmpty() ? p : canonical;
}

// A picked file keeps its own name (a symlink stays the link, not its
// target); only the folder it sits in is resolved, the way Boost keys are.
QString BoostStore::normalizedZapPath(const QString &path)
{
    const QString p = normalizedPathNoResolve(path);
    if (p.isEmpty() || isUri(p))
        return p;
    const QFileInfo info(p);
    const QString parent = normalizedPath(info.path());
    return parent.endsWith('/') ? parent + info.fileName() : parent + QLatin1Char('/') + info.fileName();
}

QString BoostStore::normalizedPathNoResolve(const QString &path)
{
    QString p = path.trimmed();
    if (p.startsWith(QLatin1String("file://")))
        p = QUrl(p).toLocalFile();
    if (p.isEmpty() || isUri(p))
        return p;
    if (p == QLatin1String("~"))
        p = QDir::homePath();
    else if (p.startsWith(QLatin1String("~/")))
        p = QDir::homePath() + p.mid(1);
    return QDir::cleanPath(p);
}

QString BoostStore::parentOf(const QString &path)
{
    if (isUri(path)) {
        const int schemeEnd = path.indexOf(QLatin1String("://")) + 3;
        const int slash = path.lastIndexOf('/');
        if (slash < schemeEnd)
            return {};
        // "sftp://host/dir" -> "sftp://host"; the host itself has no parent.
        return path.left(slash);
    }
    if (path == QLatin1String("/"))
        return {};
    const int slash = path.lastIndexOf('/');
    if (slash < 0)
        return {};
    return slash == 0 ? QStringLiteral("/") : path.left(slash);
}

QVariantMap BoostStore::sanitized(const QVariantMap &boost)
{
    QVariantMap out;
    for (auto it = boost.cbegin(); it != boost.cend(); ++it) {
        const QString &key = it.key();
        const QVariant &v = it.value();
        if (kStringKeys.contains(key)) {
            if (v.typeId() != QMetaType::QString || v.toString().isEmpty())
                continue;
            if (kColourKeys.contains(key)) {
                static const QRegularExpression hex(QStringLiteral("^(#([0-9a-fA-F]{6}|[0-9a-fA-F]{8})|@label[0-7])$"));
                const QString colour = v.toString().trimmed();
                if (hex.match(colour).hasMatch())
                    out.insert(key, colour.toLower());
            } else {
                out.insert(key, v.toString());
            }
        } else if (kNumberKeys.contains(key)) {
            bool ok = false;
            const double d = v.typeId() == QMetaType::QString ? 0 : v.toDouble(&ok);
            if (ok && std::isfinite(d))
                out.insert(key, clampedNumber(key, d));
        } else if (kBoolKeys.contains(key)) {
            if (v.typeId() == QMetaType::Bool)
                out.insert(key, v.toBool());
        } else if (kListKeys.contains(key)) {
            QStringList list;
            for (const QVariant &item : v.toList()) {
                const QString s = item.toString().trimmed();
                if (s.isEmpty())
                    continue;
                const QString value = key == QLatin1String("zapPaths") ? normalizedZapPath(s) : s;
                if (!list.contains(value))
                    list.append(value);
            }
            if (!list.isEmpty())
                out.insert(key, list);
        }
    }
    if (out.size() == 1 && out.contains("thisFolderOnly"))
        out.clear();
    return out;
}

void BoostStore::load()
{
    m_boosts.clear();
    QFile f(m_filePath);
    if (!f.exists())
        return;
    if (!f.open(QIODevice::ReadOnly))
        return;
    QJsonParseError error;
    const QJsonDocument doc = QJsonDocument::fromJson(f.readAll(), &error);
    f.close();
    const QJsonObject root = doc.object();
    const bool usable = error.error == QJsonParseError::NoError && doc.isObject()
        && root.value("version").toInt(1) == 1
        && (!root.contains("boosts") || root.value("boosts").isObject());
    if (!usable) {
        // Keep what the user had; write nothing over it until it is set aside.
        const QString bad = m_filePath + QStringLiteral(".bad");
        QFile::remove(bad);
        if (!QFile::rename(m_filePath, bad)) {
            m_readOnly = true;
            qWarning() << "HyprFM: boosts.json is unusable and could not be set aside; Boosts are not saved this session";
            return;
        }
        qWarning() << "HyprFM: boosts.json is unusable; kept as" << bad;
        return;
    }
    const QJsonObject boosts = root.value("boosts").toObject();
    for (auto it = boosts.begin(); it != boosts.end(); ++it) {
        if (!it.value().isObject())
            continue;
        const QVariantMap clean = sanitized(it.value().toObject().toVariantMap());
        if (!clean.isEmpty())
            m_boosts.insert(normalizedPath(it.key()), clean);
    }
}

void BoostStore::save() const
{
    if (m_readOnly)
        return;
    QDir().mkpath(QFileInfo(m_filePath).absolutePath());
    QJsonObject boosts;
    for (auto it = m_boosts.cbegin(); it != m_boosts.cend(); ++it)
        boosts.insert(it.key(), QJsonObject::fromVariantMap(it.value()));
    QJsonObject root;
    root.insert("version", 1);
    root.insert("boosts", boosts);
    QSaveFile file(m_filePath);
    if (!file.open(QIODevice::WriteOnly)) {
        qWarning() << "HyprFM: cannot write" << m_filePath;
        return;
    }
    file.write(QJsonDocument(root).toJson(QJsonDocument::Indented));
    file.commit();
}

void BoostStore::changed()
{
    save();
    ++m_revision;
    emit boostsChanged();
}

QVariantMap BoostStore::boostFor(const QString &path) const
{
    return m_boosts.value(normalizedPath(path));
}

bool BoostStore::hasBoost(const QString &path) const
{
    return m_boosts.contains(normalizedPath(path));
}

QVariantMap BoostStore::effectiveBoost(const QString &path) const
{
    const QString start = normalizedPath(path);
    if (start.isEmpty() || m_boosts.isEmpty())
        return {};
    for (QString candidate = start; !candidate.isEmpty(); candidate = parentOf(candidate)) {
        const auto it = m_boosts.constFind(candidate);
        if (it == m_boosts.cend())
            continue;
        const bool own = candidate == start;
        if (!own && it->value("thisFolderOnly").toBool())
            continue;
        QVariantMap result = *it;
        if (!own)
            result.remove("zapPaths");
        result.insert("source", candidate);
        return result;
    }
    return {};
}

void BoostStore::setBoost(const QString &path, const QVariantMap &boost)
{
    const QString key = normalizedPath(path);
    if (key.isEmpty())
        return;
    const QVariantMap clean = sanitized(boost);
    if (clean.isEmpty()) {
        if (m_boosts.remove(key) > 0)
            changed();
        return;
    }
    if (m_boosts.value(key) == clean)
        return;
    m_boosts.insert(key, clean);
    changed();
}

void BoostStore::resetSection(const QString &path, const QString &section)
{
    const QString key = normalizedPath(path);
    if (!m_boosts.contains(key))
        return;
    QVariantMap boost = m_boosts.value(key);
    for (const QString &k : sectionKeys(section))
        boost.remove(k);
    setBoost(key, boost);
}

void BoostStore::removeBoost(const QString &path)
{
    if (m_boosts.remove(normalizedPath(path)) > 0)
        changed();
}

void BoostStore::renamePath(const QString &from, const QString &to)
{
    // The old path no longer exists, so it can't be canonicalised whole; its
    // parent still does (home behind a symlink: /home -> /var/home).
    const QString oldRoot = isUri(from) ? normalizedPath(from) : normalizedZapPath(from);
    const QString newRoot = normalizedPath(to);
    if (oldRoot.isEmpty() || newRoot.isEmpty() || oldRoot == newRoot)
        return;
    QMap<QString, QVariantMap> next;
    bool touched = false;
    for (auto it = m_boosts.cbegin(); it != m_boosts.cend(); ++it) {
        QVariantMap boost = it.value();
        QStringList zapped = boost.value("zapPaths").toStringList();
        for (QString &p : zapped) {
            if (isUnder(p, oldRoot)) {
                p = replacePrefix(p, oldRoot, newRoot);
                touched = true;
            }
        }
        if (!zapped.isEmpty())
            boost.insert("zapPaths", zapped);
        QString key = it.key();
        if (isUnder(key, oldRoot)) {
            key = replacePrefix(key, oldRoot, newRoot);
            touched = true;
        }
        next.insert(key, boost);
    }
    if (!touched)
        return;
    m_boosts = next;
    changed();
}

#include "services/uifontoverride.h"

#include <QtGlobal>
#include <cmath>

UiFontOverride::UiFontOverride(QObject *parent)
    : QObject(parent)
{
}

void UiFontOverride::setOverride(const QString &family, double scale)
{
    const QString f = family.trimmed();
    const double s = (std::isfinite(scale) && scale > 0) ? qBound(0.75, scale, 1.5) : 1.0;
    if (f == m_family && qFuzzyCompare(s, m_scale))
        return;
    m_family = f;
    m_scale = s;
    emit changed();
}

void UiFontOverride::clearOverride()
{
    setOverride(QString(), 1.0);
}

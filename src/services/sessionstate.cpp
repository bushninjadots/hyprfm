#include "services/sessionstate.h"

void SessionState::setGridColumns(int value)
{
    if (m_gridColumns == value) return;
    m_gridColumns = value;
    emit gridColumnsChanged();
}

void SessionState::setRowHeightDetailed(int value)
{
    if (m_rowHeightDetailed == value) return;
    m_rowHeightDetailed = value;
    emit rowHeightDetailedChanged();
}

void SessionState::setRowHeightMiller(int value)
{
    if (m_rowHeightMiller == value) return;
    m_rowHeightMiller = value;
    emit rowHeightMillerChanged();
}

void SessionState::setInspectorWidth(int value)
{
    if (m_inspectorWidth == value) return;
    m_inspectorWidth = value;
    emit inspectorWidthChanged();
}

void SessionState::setInspectorSections(const QString &value)
{
    if (m_inspectorSections == value) return;
    m_inspectorSections = value;
    emit inspectorSectionsChanged();
}

void SessionState::restoreInspectorState(const QJsonObject &session)
{
    setInspectorWidth(session.value(QStringLiteral("inspectorWidth")).toInt());
    setInspectorSections(session.value(QStringLiteral("inspectorSections")).toString());
}

void SessionState::saveInspectorState(QJsonObject *session) const
{
    if (!session)
        return;
    (*session)[QStringLiteral("inspectorWidth")] = m_inspectorWidth;
    (*session)[QStringLiteral("inspectorSections")] = m_inspectorSections;
}

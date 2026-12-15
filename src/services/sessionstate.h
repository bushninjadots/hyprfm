#pragma once
#include <QJsonObject>
#include <QObject>
#include <QString>

// Session-scoped view state persisted in session.json (never config.toml).
// Currently the zoom remembered for each view, the inspector width and the
// expanded state of its sections. Values default to 0/empty, meaning "nothing
// saved yet": the views then keep their built-in defaults. Missing keys in an
// older session.json are simply left at those defaults.
class SessionState : public QObject
{
    Q_OBJECT
    Q_PROPERTY(int gridColumns READ gridColumns WRITE setGridColumns NOTIFY gridColumnsChanged)
    // Grid zoom the session saves instead of gridColumns while a Zen Boost
    // changes it; -1 = save gridColumns.
    Q_PROPERTY(int savedGridColumns READ savedGridColumns WRITE setSavedGridColumns NOTIFY savedGridColumnsChanged)
    Q_PROPERTY(int rowHeightDetailed READ rowHeightDetailed WRITE setRowHeightDetailed NOTIFY rowHeightDetailedChanged)
    Q_PROPERTY(int rowHeightMiller READ rowHeightMiller WRITE setRowHeightMiller NOTIFY rowHeightMillerChanged)
    Q_PROPERTY(int inspectorWidth READ inspectorWidth WRITE setInspectorWidth NOTIFY inspectorWidthChanged)
    Q_PROPERTY(QString inspectorSections READ inspectorSections WRITE setInspectorSections NOTIFY inspectorSectionsChanged)

public:
    explicit SessionState(QObject *parent = nullptr) : QObject(parent) {}

    int gridColumns() const { return m_gridColumns; }
    int savedGridColumns() const { return m_savedGridColumns; }
    void setSavedGridColumns(int value)
    {
        if (m_savedGridColumns == value) return;
        m_savedGridColumns = value;
        emit savedGridColumnsChanged();
    }
    // What session.json gets.
    int sessionGridColumns() const { return m_savedGridColumns >= 0 ? m_savedGridColumns : m_gridColumns; }
    void setGridColumns(int value);

    int rowHeightDetailed() const { return m_rowHeightDetailed; }
    void setRowHeightDetailed(int value);

    int rowHeightMiller() const { return m_rowHeightMiller; }
    void setRowHeightMiller(int value);

    // 0 = unset; the window then keeps its built-in inspector width.
    int inspectorWidth() const { return m_inspectorWidth; }
    void setInspectorWidth(int value);

    // Compact JSON object mapping a stable section key to its expanded bool.
    QString inspectorSections() const { return m_inspectorSections; }
    void setInspectorSections(const QString &value);

    // The inspector half of session.json, shared by main.cpp and its tests so
    // missing keys in an older file keep the defaults above.
    void restoreInspectorState(const QJsonObject &session);
    void saveInspectorState(QJsonObject *session) const;

signals:
    void gridColumnsChanged();
    void savedGridColumnsChanged();
    void rowHeightDetailedChanged();
    void rowHeightMillerChanged();
    void inspectorWidthChanged();
    void inspectorSectionsChanged();

private:
    int m_gridColumns = 0;
    int m_savedGridColumns = -1;
    int m_rowHeightDetailed = 0;
    int m_rowHeightMiller = 0;
    int m_inspectorWidth = 0;
    QString m_inspectorSections;
};

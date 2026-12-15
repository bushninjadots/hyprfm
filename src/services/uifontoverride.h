#pragma once

#include <QObject>
#include <QString>

// A Zen Boost's font for the whole UI while its folder is open. main.cpp
// builds the application font from the config family unless family is set
// here, and multiplies its size by scale. Empty family / scale 1 = no override.
class UiFontOverride : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QString family READ family NOTIFY changed)
    Q_PROPERTY(double scale READ scale NOTIFY changed)

public:
    explicit UiFontOverride(QObject *parent = nullptr);

    QString family() const { return m_family; }
    double scale() const { return m_scale; }

    // scale is clamped to 0.75..1.5; anything else (0, NaN) means 1.
    Q_INVOKABLE void setOverride(const QString &family, double scale);
    Q_INVOKABLE void clearOverride();

signals:
    void changed();

private:
    QString m_family;
    double m_scale = 1.0;
};

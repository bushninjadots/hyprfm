#pragma once

#include <QObject>
#include <QVariantMap>

class MetadataExtractor : public QObject
{
    Q_OBJECT
    Q_PROPERTY(bool hasExifSupport READ hasExifSupport NOTIFY supportChanged)
    Q_PROPERTY(bool hasTagLibSupport READ hasTagLibSupport NOTIFY supportChanged)
    Q_PROPERTY(bool hasVideoSupport READ hasVideoSupport NOTIFY supportChanged)
    Q_PROPERTY(bool hasPdfSupport READ hasPdfSupport NOTIFY supportChanged)

public:
    explicit MetadataExtractor(QObject *parent = nullptr);

    bool hasExifSupport() const;
    bool hasTagLibSupport() const;
    bool hasVideoSupport() const;
    bool hasPdfSupport() const;

    // Blocking: runs exiftool/ffprobe/pdfinfo. Never call it from a QML handler.
    Q_INVOKABLE QVariantMap extract(const QString &path) const;
    // Runs extract() on the global thread pool and emits metadataReady() on
    // this object's thread. Returns the request id the signal carries.
    Q_INVOKABLE int extractAsync(const QString &path);
    Q_INVOKABLE QString missingDepsHint(const QString &mimeType) const;

public slots:
    void refreshSupport();

signals:
    void supportChanged();
    void metadataReady(int requestId, const QString &path, const QVariantMap &metadata);

private:
    int m_nextRequestId = 0;
    QVariantMap extractImage(const QString &path) const;
    QVariantMap extractAudio(const QString &path) const;
    QVariantMap extractVideo(const QString &path) const;
    QVariantMap extractPdf(const QString &path) const;
};

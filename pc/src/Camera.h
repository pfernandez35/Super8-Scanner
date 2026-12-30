#pragma once

#include <QImage>
#include <QList>
#include <QObject>
#include <QString>
#include <QStringList>

// Common interface for the real Sony camera and the simulated one.
// All methods must be called from the GUI thread; signals are emitted on it too.
class Camera : public QObject {
    Q_OBJECT

public:
    // Capture format settings first, then exposure settings
    enum class Setting { FileFormat, RawFileType, JpegHeifSwitch, ImageQuality, ImageSize,
                         Iso, Aperture, WhiteBalance, ColorTemperature };
    Q_ENUM(Setting)

    struct Option {
        QString label;
        quint64 value = 0;
    };

    struct SettingState {
        bool          supported = false;
        bool          writable  = false;
        quint64       current   = 0;
        QList<Option> options;
    };

    explicit Camera(QObject* parent = nullptr);

    virtual QString displayName() const = 0;

    // Connection is asynchronous: open() returns immediately, then connectedChanged(true)
    // or errorOccurred() follows.
    virtual void open() = 0;
    virtual void close() = 0;
    virtual bool isOpen() const = 0;

    // Returns the latest live view frame, or a null image if none is available.
    virtual QImage grabLiveView() = 0;

    // Folder where captured files are written.
    virtual void setOutputDirectory(const QString& dir) = 0;

    // Asynchronous: emits captured() with every file of the shot (e.g. ARW + JPG),
    // or captureFailed().
    virtual void capture() = 0;

    virtual SettingState setting(Setting s) = 0;
    virtual bool setSetting(Setting s, quint64 value, QString* error) = 0;

    static QString settingName(Setting s);
    static bool isCaptureFormat(Setting s);

signals:
    void connectedChanged(bool connected);
    void errorOccurred(const QString& message);
    void captured(const QStringList& files);
    void captureFailed(const QString& message);
    void settingsChanged();
    void logMessage(const QString& message);
};

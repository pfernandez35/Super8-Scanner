#pragma once

#include "Camera.h"

#include <memory>

// Sony Camera Remote SDK (CrSDK v2) camera, connected over USB in "PC Remote" mode.
// The SDK headers stay in SonyCamera.cpp so the rest of the app never includes them.
class SonyCamera : public Camera {
    Q_OBJECT

public:
    ~SonyCamera() override;

    // Must be called once before discover(), and releaseSdk() once at exit.
    static bool initSdk(QString* error);
    static void releaseSdk();

    // Lists the cameras currently visible to the SDK. A quick search finds USB cameras in a
    // few ms; a thorough one also waits for network cameras (about 5 s).
    static QList<SonyCamera*> discover(QObject* parent, QString* error, bool thorough = false);

    QString displayName() const override;
    void open() override;
    void close() override;
    bool isOpen() const override;
    QImage grabLiveView() override;
    void setOutputDirectory(const QString& dir) override;
    void capture() override;
    SettingState setting(Setting s) override;
    bool setSetting(Setting s, quint64 value, QString* error) override;

private:
    struct Impl;
    explicit SonyCamera(std::unique_ptr<Impl> impl, QObject* parent);

    void startConnect();
    void connectFailed(quint32 code, const QString& message);
    void onConnected();
    void onDisconnected(quint32 reason);
    void onFileDownloaded(const QString& file);
    void onSdkError(quint32 code);
    void applyPcRemoteDefaults();
    int  filesPerShot();

    std::unique_ptr<Impl> d;
};

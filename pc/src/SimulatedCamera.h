#pragma once

#include "Camera.h"

#include <QElapsedTimer>
#include <QHash>

// Fake camera used to work on the UI and the scan flow without the FX2.
// It renders a synthetic film frame and writes it as a JPEG on capture.
class SimulatedCamera : public Camera {
    Q_OBJECT

public:
    explicit SimulatedCamera(QObject* parent = nullptr);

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
    QImage renderFrame(const QSize& size, int frameNumber, double phase) const;

    bool                   m_open = false;
    bool                   m_capturing = false;
    int                    m_shotCount = 0;
    QString                m_outputDir;
    QElapsedTimer          m_clock;
    QHash<Setting, quint64> m_values;
};

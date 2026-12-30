#pragma once

#include "MotionDetector.h"

#include <QElapsedTimer>
#include <QImage>
#include <QObject>
#include <QPointer>
#include <QString>
#include <QTimer>

class ArduinoController;
class Camera;

// Scan loop. Captured files are renamed frame_000001.jpg, frame_000002.jpg...
//  - Stop and go: capture the frame in the gate, advance one frame, wait for the film
//    to settle, capture again...
//  - Continuous (intermittent transport): the motor never stops; the Arduino reports
//    every new frame in the gate and it is shot while the film stands still. If the
//    camera is slower than the motor, frames are skipped (and reported). With
//    waitForCamera, the motor instead brakes at the hold point until the shot is done.
//    With the LiveView trigger, the shot is not timed by the Arduino's step count but by
//    the live view: the picture moves (film jump), then stands still -> shot. The step
//    count is only a safety net.
class ScanManager : public QObject {
    Q_OBJECT

public:
    enum class State { Idle, Capturing, Advancing, Settling, Paused };
    Q_ENUM(State)

    enum class Trigger { StepCount, LiveView };

    struct Config {
        QString framesDir;
        int     startIndex       = 1;      // number of the first frame file
        int     totalFrames      = 0;      // 0 = until stopped
        bool    continuous       = false;
        bool    waitForCamera    = false;  // continuous: never skip a frame, brake if needed
        Trigger trigger          = Trigger::StepCount;   // continuous mode only
        int     settleMs         = 300;    // pause after each move / new frame, before capturing
        int     captureTimeoutMs = 15000;
    };

    ScanManager(ArduinoController* arduino, QObject* parent = nullptr);

    void setCamera(Camera* camera);

    bool start(const Config& config, QString* error);
    void pause();
    void resume();
    void stop();

    State state() const { return m_state; }
    bool  isRunning() const { return m_state != State::Idle; }
    int   capturedCount() const { return m_captured; }
    int   totalFrames() const { return m_config.totalFrames; }
    int   skippedFrames() const { return m_skipped; }
    int   fallbackShots() const { return m_fallbackShots; }
    double secondsPerFrame() const;
    // Average time from shutter release to files received (0 before the first frame)
    double cameraSecondsPerFrame() const { return m_captured > 0 ? m_cameraMs / 1000.0 / m_captured : 0.0; }

    // Next free frame number in a frames folder (1 if empty).
    static int nextFrameIndex(const QString& framesDir);
    static QString frameFileName(int index, const QString& extension);

signals:
    void stateChanged(ScanManager::State state);
    void frameCaptured(int index, const QString& previewFile);
    void progress(int captured, int total);
    void message(const QString& text);
    void finished(int captured);

private:
    enum class Next { Capture, Advance };

    void capture();
    void advance();
    void onCaptured(const QStringList& files);
    void onCaptureFailed(const QString& reason);
    void onMoveFinished();
    void onArduinoError(const QString& reason);
    void onFrameReached(int frame);
    void startRun(bool firstFrameShot);
    void stopRun();
    bool liveTrigger() const { return m_config.continuous && m_config.trigger == Trigger::LiveView; }
    void onLiveTick();
    void finishCalibration();
    void shootSoon();
    void pauseWithError(const QString& reason, Next retry);
    void afterFrame();
    void finish();
    void setState(State s);

    ArduinoController* m_arduino;
    QPointer<Camera>   m_camera;
    Config             m_config;
    State              m_state = State::Idle;
    Next               m_next = Next::Capture;
    int                m_index = 1;
    int                m_captured = 0;
    bool               m_pauseRequested = false;
    bool               m_stopRequested = false;
    // Continuous mode, frame numbers as counted by the Arduino since CMD:RUN
    bool               m_runActive = false;      // from CMD:RUN until RSP:DONE
    bool               m_stopSent = false;
    bool               m_resumePending = false;
    int                m_skipped = 0;
    double             m_framePeriodMs = 0;      // measured time between two frames
    QElapsedTimer      m_frameClock;             // since the last frame reached the gate
    // Live view trigger
    MotionDetector     m_detector;
    QTimer             m_liveTimer;
    QImage             m_lastLive;
    QElapsedTimer      m_liveClock;
    int                m_liveFrames = 0;
    bool               m_calibrating = false;
    bool               m_triggerPending = false;   // jump detected during a capture
    int                m_gateAtShot = 0;           // Arduino frame count at the last shot
    int                m_fallbackShots = 0;
    int                m_gateFrame = 0;      // frame currently in the gate
    int                m_shotFrame = -1;     // last frame shot
    int                m_captureFrame = 0;   // frame being shot
    QTimer             m_settleTimer;
    QTimer             m_captureTimeout;
    QElapsedTimer      m_clock;
    QElapsedTimer      m_shotClock;
    qint64             m_cameraMs = 0;
};

#include "ScanManager.h"

#include "ArduinoController.h"
#include "Camera.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>

ScanManager::ScanManager(ArduinoController* arduino, QObject* parent)
    : QObject(parent)
    , m_arduino(arduino)
{
    m_settleTimer.setSingleShot(true);
    connect(&m_settleTimer, &QTimer::timeout, this, &ScanManager::capture);

    m_captureTimeout.setSingleShot(true);
    connect(&m_captureTimeout, &QTimer::timeout, this, [this] {
        onCaptureFailed(tr("no image received from the camera"));
    });

    m_liveTimer.setInterval(15);
    connect(&m_liveTimer, &QTimer::timeout, this, &ScanManager::onLiveTick);

    connect(m_arduino, &ArduinoController::moveFinished, this, &ScanManager::onMoveFinished);
    connect(m_arduino, &ArduinoController::frameReached, this, &ScanManager::onFrameReached);
    connect(m_arduino, &ArduinoController::errorReceived, this, &ScanManager::onArduinoError);
    connect(m_arduino, &ArduinoController::connectionLost, this, [this](const QString& reason) {
        if (isRunning()) pauseWithError(tr("Arduino disconnected: %1").arg(reason), m_next);
    });
}

void ScanManager::setCamera(Camera* camera) {
    if (m_camera) disconnect(m_camera, nullptr, this, nullptr);
    m_camera = camera;
    if (!camera) return;
    connect(camera, &Camera::captured, this, &ScanManager::onCaptured);
    connect(camera, &Camera::captureFailed, this, &ScanManager::onCaptureFailed);
    connect(camera, &Camera::connectedChanged, this, [this](bool connected) {
        if (!connected && isRunning()) pauseWithError(tr("Camera disconnected"), Next::Capture);
    });
}

bool ScanManager::start(const Config& config, QString* error) {
    if (isRunning())                       { *error = tr("A scan is already running"); return false; }
    if (!m_camera || !m_camera->isOpen())  { *error = tr("Camera not connected"); return false; }
    if (!m_arduino->isReady())             { *error = tr("Arduino not connected"); return false; }
    if (!QDir().mkpath(config.framesDir))  { *error = tr("Could not create %1").arg(config.framesDir); return false; }

    m_config = config;
    m_index = config.startIndex;
    m_captured = 0;
    m_cameraMs = 0;
    m_skipped = 0;
    m_framePeriodMs = 0;
    m_pauseRequested = false;
    m_stopRequested = false;
    m_resumePending = false;
    m_fallbackShots = 0;
    m_triggerPending = false;
    m_gateAtShot = 0;
    if (liveTrigger()) m_config.waitForCamera = false;   // the motor never waits in this mode
    m_camera->setOutputDirectory(config.framesDir);
    m_clock.start();

    emit message(m_config.continuous ? tr("Continuous scan started (frame #%1)").arg(m_index)
                                     : tr("Scan started (frame #%1)").arg(m_index));
    emit progress(0, m_config.totalFrames);

    if (liveTrigger()) {
        // Measure the live view noise while the film is still, then start
        m_detector = MotionDetector();
        m_lastLive = QImage();
        m_liveFrames = 0;
        m_liveClock.start();
        m_calibrating = true;
        setState(State::Settling);
        m_liveTimer.start();
        QTimer::singleShot(800, this, &ScanManager::finishCalibration);
        return true;
    }
    if (m_config.continuous) startRun(false);
    capture();
    return true;
}

void ScanManager::finishCalibration() {
    if (!m_calibrating || !isRunning()) return;
    m_calibrating = false;
    const double fps = m_liveFrames * 1000.0 / qMax<qint64>(1, m_liveClock.elapsed());
    if (m_detector.calibrationFrames() < 4) {
        pauseWithError(tr("The live view sends no image (%1 fps): the film jump cannot be detected").arg(fps, 0, 'f', 1),
                       Next::Capture);
        return;
    }
    emit message(tr("Live view: %1 fps, image noise %2 (motion above %3, still below %4)")
                     .arg(fps, 0, 'f', 1).arg(m_detector.noise(), 0, 'f', 2)
                     .arg(m_detector.motionThreshold(), 0, 'f', 1).arg(m_detector.stillThreshold(), 0, 'f', 1));
    if (fps < 10)
        emit message(tr("⚠ Live view below 10 fps: a quick film jump may go unseen. Slow the motor down."));
    startRun(false);
    capture();
}

// Polls the live view and watches for "moved, then still"
void ScanManager::onLiveTick() {
    if (!liveTrigger() || !m_camera || !m_camera->isOpen()) return;
    const QImage frame = m_camera->grabLiveView();
    // Not updated yet, or the same picture sent again: says nothing about the film
    // (two really distinct pictures always differ by their sensor noise)
    if (frame.isNull() || frame == m_lastLive) return;
    ++m_liveFrames;
    m_lastLive = frame;
    if (m_calibrating) {
        m_detector.calibrate(frame);
        return;
    }
    if (m_detector.feed(frame, m_liveClock.elapsed())) {
        if (m_state == State::Advancing) shootSoon();
        else if (m_state == State::Capturing || m_state == State::Paused) m_triggerPending = true;
        return;
    }
    // Safety net: no jump seen although the Arduino counted several frames (a jump
    // invisible in a static scene): shoot what is in the gate now
    if (m_state == State::Advancing && m_gateFrame - m_gateAtShot >= 3 && m_detector.isStill()) {
        ++m_fallbackShots;
        emit message(tr("⚠ No film jump seen in the live view for %1 counted frames: shooting anyway "
                        "(a frame may be missing)").arg(m_gateFrame - m_gateAtShot));
        shootSoon();
    }
}

void ScanManager::shootSoon() {
    setState(State::Settling);
    m_settleTimer.start(m_config.settleMs);
}

// Starts CMD:RUN; frame 0 is the one in the gate now
void ScanManager::startRun(bool firstFrameShot) {
    m_runActive = true;
    m_stopSent = false;
    m_gateFrame = 0;
    m_gateAtShot = 0;
    m_shotFrame = firstFrameShot ? 0 : -1;
    m_frameClock.start();
    m_arduino->runContinuous(m_config.waitForCamera);
    if (firstFrameShot && m_config.waitForCamera) m_arduino->nextFrame();
}

// Asks the motor to stop; RSP:DONE (onMoveFinished) follows
void ScanManager::stopRun() {
    if (!m_runActive || m_stopSent) return;
    m_stopSent = true;
    m_arduino->stop();
}

void ScanManager::pause() {
    if (!isRunning() || m_state == State::Paused) return;
    m_pauseRequested = true;
    emit message(tr("Pausing after the current frame…"));
}

void ScanManager::resume() {
    if (m_state != State::Paused) return;
    m_pauseRequested = false;
    emit message(tr("Resumed"));
    if (!m_config.continuous) {
        if (m_next == Next::Capture) capture();
        else advance();
        return;
    }
    if (m_runActive && m_stopSent) {   // still decelerating: go on when it has stopped
        m_resumePending = true;
        return;
    }
    if (!m_runActive) {
        // New run. The frame in the gate may be the one shot last, or a new one if the
        // motor crossed a frame while stopping
        if (liveTrigger()) {
            // The detector, armed with the last shot, tells whether the film has jumped since
            startRun(m_next == Next::Advance);
            if (m_next == Next::Advance) advance();
            else capture();
            return;
        }
        const bool gateShot = m_next == Next::Advance && m_gateFrame <= m_shotFrame;
        startRun(gateShot);
        if (gateShot) setState(State::Advancing);
        else capture();
        return;
    }
    // Waiting mode: the motor is holding, the run goes on
    if (m_next == Next::Capture) capture();
    else advance();
}

void ScanManager::stop() {
    if (!isRunning()) return;
    m_stopRequested = true;
    if (m_state == State::Paused || m_state == State::Settling
        || (m_config.continuous && m_state == State::Advancing)) {
        finish();
    } else {
        emit message(tr("Stopping after the current frame…"));
    }
}

double ScanManager::secondsPerFrame() const {
    return m_captured > 0 ? m_clock.elapsed() / 1000.0 / m_captured : 0.0;
}

QString ScanManager::frameFileName(int index, const QString& extension) {
    return QString("frame_%1.%2").arg(index, 6, 10, QChar('0')).arg(extension.toLower());
}

int ScanManager::nextFrameIndex(const QString& framesDir) {
    static const QRegularExpression re("^frame_(\\d{6})\\.");
    int last = 0;
    const auto files = QDir(framesDir).entryList({ "frame_*" }, QDir::Files);
    for (const QString& f : files) {
        const auto m = re.match(f);
        if (m.hasMatch()) last = qMax(last, m.captured(1).toInt());
    }
    return last + 1;
}

void ScanManager::capture() {
    if (!m_camera || !m_camera->isOpen()) {
        pauseWithError(tr("Camera not connected"), Next::Capture);
        return;
    }
    if (liveTrigger()) {
        m_triggerPending = false;
        m_detector.arm(m_lastLive);   // the picture being shot: wait for the next jump
        m_gateAtShot = m_gateFrame;
    } else if (m_config.continuous && m_gateFrame > m_shotFrame + 1) {
        const int skipped = m_gateFrame - m_shotFrame - 1;
        m_skipped += skipped;
        emit message(tr("⚠ %n film frame(s) skipped: the camera is slower than the motor. "
                        "Lower Max speed (Motor tab) or tick “Wait for the camera”.", "", skipped));
    }
    setState(State::Capturing);
    m_captureFrame = m_gateFrame;
    m_shotClock.start();
    m_captureTimeout.start(m_config.captureTimeoutMs);
    m_camera->capture();
}

void ScanManager::advance() {
    setState(State::Advancing);
    if (!m_config.continuous) {
        m_arduino->advanceFrames(1);
        return;
    }
    if (liveTrigger()) {
        if (m_triggerPending) {   // the film jumped during the capture and is already still
            m_triggerPending = false;
            shootSoon();
        }
        return;                   // otherwise onLiveTick() shoots
    }
    if (m_config.waitForCamera) m_arduino->nextFrame();   // the motor may go past the next frame
    if (m_gateFrame <= m_shotFrame) return;                // wait for it (onFrameReached)

    // The camera was late and a new frame is already in the gate. Without waiting, it is
    // shot only early enough in its cycle, before the film jumps again
    const bool late = !m_config.waitForCamera && m_framePeriodMs > 0
                      && m_frameClock.elapsed() > m_framePeriodMs * 0.5;
    if (late) return;   // the next frame will be shot instead
    setState(State::Settling);
    m_settleTimer.start(m_config.settleMs);
}

void ScanManager::onCaptured(const QStringList& files) {
    if (m_state != State::Capturing) return;   // test shot taken outside of the scan
    m_captureTimeout.stop();
    m_cameraMs += m_shotClock.elapsed();

    QString preview;
    for (const QString& src : files) {
        const QFileInfo info(src);
        const QString dst = QDir(m_config.framesDir).filePath(frameFileName(m_index, info.suffix()));
        QFile::remove(dst);
        if (!QFile::rename(src, dst)) {
            // Different volume: fall back to copy
            if (!QFile::copy(src, dst)) {
                pauseWithError(tr("Could not save %1").arg(dst), Next::Capture);
                return;
            }
            QFile::remove(src);
        }
        const QString ext = info.suffix().toLower();
        if (preview.isEmpty() || ext != "arw") preview = dst;   // Qt cannot decode ARW
    }

    ++m_captured;
    m_shotFrame = m_captureFrame;
    emit frameCaptured(m_index, preview);
    emit progress(m_captured, m_config.totalFrames);
    ++m_index;
    afterFrame();
}

void ScanManager::afterFrame() {
    if (m_stopRequested || (m_config.totalFrames > 0 && m_captured >= m_config.totalFrames)) {
        finish();
    } else if (m_config.continuous && !m_runActive) {
        pauseWithError(tr("The motor run was interrupted"), Next::Advance);
    } else if (m_pauseRequested) {
        if (m_config.continuous && !m_config.waitForCamera) stopRun();
        m_next = Next::Advance;
        setState(State::Paused);
        emit message(tr("Paused"));
    } else {
        advance();
    }
}

void ScanManager::onCaptureFailed(const QString& reason) {
    if (m_state != State::Capturing) return;
    m_captureTimeout.stop();
    pauseWithError(tr("Capture of frame #%1 failed: %2").arg(m_index).arg(reason), Next::Capture);
}

void ScanManager::onFrameReached(int frame) {
    if (!m_config.continuous || !m_runActive || !isRunning()) return;
    if (frame == m_gateFrame + 1 && m_frameClock.isValid() && !m_stopSent) {
        const double ms = m_frameClock.elapsed();
        m_framePeriodMs = m_framePeriodMs > 0 ? 0.8 * m_framePeriodMs + 0.2 * ms : ms;
    }
    m_frameClock.start();
    m_gateFrame = frame;
    if (liveTrigger()) return;   // only counted, the live view times the shots
    if (m_state == State::Advancing && frame > m_shotFrame) {
        // The film has just jumped: it stands still until the next frame
        setState(State::Settling);
        m_settleTimer.start(m_config.settleMs);
    }
}

void ScanManager::onMoveFinished() {
    if (m_config.continuous) {
        // RSP:DONE ends a run: expected after stopRun(), otherwise the motor stopped on its own
        const bool unexpected = m_runActive && !m_stopSent;
        m_runActive = false;
        m_stopSent = false;
        if (!isRunning()) return;
        if (unexpected && m_state != State::Capturing && m_state != State::Paused)
            pauseWithError(tr("The motor run stopped"), m_state == State::Settling ? Next::Capture : Next::Advance);
        if (m_resumePending) {
            m_resumePending = false;
            resume();
        }
        return;
    }
    if (m_state != State::Advancing) return;
    if (m_stopRequested) { finish(); return; }
    setState(State::Settling);
    m_settleTimer.start(m_config.settleMs);
}

void ScanManager::onArduinoError(const QString& reason) {
    if (m_config.continuous && isRunning()) {
        // A refused run (BUSY) or a disabled driver: no RSP:DONE will come
        if (reason != "BUSY" && reason != "DISABLED") return;
        m_runActive = false;
        m_stopSent = false;
        if (m_state == State::Capturing) return;   // afterFrame() pauses
        if (m_state != State::Paused)
            pauseWithError(tr("Motor run refused: %1").arg(reason), m_state == State::Settling ? Next::Capture : Next::Advance);
        return;
    }
    if (m_state != State::Advancing) return;
    pauseWithError(tr("Film advance refused: %1").arg(reason), Next::Advance);
}

void ScanManager::pauseWithError(const QString& reason, Next retry) {
    m_settleTimer.stop();
    m_captureTimeout.stop();
    if (m_config.continuous && !m_config.waitForCamera) stopRun();   // no frame must go by
    m_next = retry;
    m_pauseRequested = false;
    setState(State::Paused);
    emit message(tr("⚠ %1 — fix it, then click Resume").arg(reason));
}

void ScanManager::finish() {
    m_settleTimer.stop();
    m_captureTimeout.stop();
    if (m_config.continuous) stopRun();
    m_liveTimer.stop();
    m_calibrating = false;
    m_resumePending = false;
    setState(State::Idle);
    if (m_skipped > 0)
        emit message(tr("⚠ %n film frame(s) were skipped during this scan", "", m_skipped));
    if (m_fallbackShots > 0)
        emit message(tr("⚠ %n shot(s) taken without seeing the film jump: check those frames", "", m_fallbackShots));
    emit message(tr("Scan finished: %n frame(s)", "", m_captured));
    emit finished(m_captured);
}

void ScanManager::setState(State s) {
    if (m_state == s) return;
    m_state = s;
    emit stateChanged(s);
}

#pragma once

#include <QImage>
#include <QVector>

// Detects the film jump in the live view: "the image moved, then stood still again".
// Each live view frame is reduced to a small grey thumbnail and compared with the
// previous one (mean absolute difference, 0-255) to see motion. Stillness is judged
// against a fixed anchor image over a minimum time: a slow slide, invisible from one
// frame to the next, adds up against the anchor. Thresholds follow the image noise,
// measured with calibrate() while the film is still.
class MotionDetector {
public:
    // Feed live view frames while the film is still (before the motor starts)
    void calibrate(const QImage& liveFrame);
    int  calibrationFrames() const { return m_calibrationFrames; }
    double noise() const { return m_noise; }

    // Image of the frame being shot: from now on, wait for a jump then stillness
    void arm(const QImage& shotFrame);

    // True once per arm(): the image has moved (or differs from the shot frame) and has
    // since stayed in place for kStillMs. timeMs: monotonic time of the frame. Frames
    // repeated by the camera must not be fed: they look still even if the film moves.
    bool feed(const QImage& liveFrame, qint64 timeMs);

    bool isStill() const { return m_stillCount >= kStillFrames && m_stillMs >= kStillMs; }
    double lastDifference() const { return m_lastDiff; }
    double motionThreshold() const;
    double stillThreshold() const;

    static QVector<uchar> thumbnail(const QImage& image);
    static double difference(const QVector<uchar>& a, const QVector<uchar>& b);

private:
    static constexpr int    kStillFrames = 3;    // frames matching the anchor
    static constexpr qint64 kStillMs     = 200;  // and time since the anchor

    QVector<uchar> m_prev;
    QVector<uchar> m_reference;
    QVector<uchar> m_anchor;         // first image of the current still period
    qint64 m_anchorTime = 0;
    qint64 m_stillMs = 0;
    double m_noise = 0;
    int    m_calibrationFrames = 0;
    double m_lastDiff = 0;
    int    m_stillCount = 0;
    bool   m_armed = false;
    bool   m_sawMotion = false;
};

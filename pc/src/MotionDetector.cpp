#include "MotionDetector.h"

#include <QtMath>

namespace {
constexpr int kThumbWidth = 64;
constexpr int kThumbHeight = 48;
}

QVector<uchar> MotionDetector::thumbnail(const QImage& image) {
    if (image.isNull()) return {};
    const QImage small = image.scaled(kThumbWidth, kThumbHeight, Qt::IgnoreAspectRatio, Qt::SmoothTransformation)
                             .convertToFormat(QImage::Format_Grayscale8);
    QVector<uchar> pixels(kThumbWidth * kThumbHeight);
    for (int y = 0; y < kThumbHeight; ++y)
        memcpy(pixels.data() + y * kThumbWidth, small.constScanLine(y), kThumbWidth);
    return pixels;
}

double MotionDetector::difference(const QVector<uchar>& a, const QVector<uchar>& b) {
    if (a.isEmpty() || a.size() != b.size()) return 0;
    qint64 sum = 0;
    for (int i = 0; i < a.size(); ++i) sum += qAbs(int(a[i]) - int(b[i]));
    return double(sum) / a.size();
}

// A jump moves the whole picture by a frame: far above the noise of a still image
double MotionDetector::motionThreshold() const { return qMax(4.0, 6.0 * m_noise); }
double MotionDetector::stillThreshold() const  { return qMax(1.5, 2.5 * m_noise); }

void MotionDetector::calibrate(const QImage& liveFrame) {
    const QVector<uchar> thumb = thumbnail(liveFrame);
    if (thumb.isEmpty()) return;
    if (!m_prev.isEmpty()) {
        const double d = difference(thumb, m_prev);
        // Running mean of the frame-to-frame difference of a still image
        m_noise = (m_noise * m_calibrationFrames + d) / (m_calibrationFrames + 1);
        ++m_calibrationFrames;
    }
    m_prev = thumb;
}

void MotionDetector::arm(const QImage& shotFrame) {
    const QVector<uchar> thumb = thumbnail(shotFrame);
    if (!thumb.isEmpty()) m_reference = thumb;
    else m_reference = m_prev;
    m_armed = true;
    m_sawMotion = false;
    m_anchor.clear();   // stillness must be observed again from scratch
    m_stillCount = 0;
    m_stillMs = 0;
}

bool MotionDetector::feed(const QImage& liveFrame, qint64 timeMs) {
    const QVector<uchar> thumb = thumbnail(liveFrame);
    if (thumb.isEmpty()) return false;

    m_lastDiff = m_prev.isEmpty() ? 0 : difference(thumb, m_prev);
    m_prev = thumb;

    if (m_lastDiff > motionThreshold()) m_sawMotion = true;

    if (m_anchor.isEmpty() || m_lastDiff >= stillThreshold()
        || difference(thumb, m_anchor) >= stillThreshold()) {
        // Moving, even slowly: restart the still period from this image
        m_anchor = thumb;
        m_anchorTime = timeMs;
        m_stillCount = 0;
        m_stillMs = 0;
    } else {
        ++m_stillCount;
        m_stillMs = timeMs - m_anchorTime;
    }

    if (!m_armed || !isStill()) return false;
    // The jump may have happened while the live view was frozen (during a capture):
    // then the picture differs from the shot frame although no motion was seen
    const bool changed = difference(thumb, m_reference) > motionThreshold();
    if (!m_sawMotion && !changed) return false;
    m_armed = false;
    return true;
}

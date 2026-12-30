#include "VideoPlayer.h"

#include <QCheckBox>
#include <QDesktopServices>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QLabel>
#include <QPainter>
#include <QPushButton>
#include <QSlider>
#include <QStackedWidget>
#include <QUrl>
#include <QVBoxLayout>
#include <QVideoFrame>
#include <QVideoSink>
#include <QVideoWidget>

class FrameView : public QWidget {
public:
    void setImage(const QImage& image) { m_image = image; update(); }

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.fillRect(rect(), Qt::black);
        if (m_image.isNull()) return;
        const QSize scaled = m_image.size().scaled(size(), Qt::KeepAspectRatio);
        p.setRenderHint(QPainter::SmoothPixmapTransform);
        p.drawImage(QRect(QPoint((width() - scaled.width()) / 2, (height() - scaled.height()) / 2), scaled), m_image);
    }

private:
    QImage m_image;
};

namespace {
// Reduces a frame to at most maxWidth pixels wide. Reading the pixels directly is much
// faster than QVideoFrame::toImage(), which converts the full picture (33 MP) first
QImage reducedImage(QVideoFrame frame, int maxWidth) {
    const int width = frame.width(), height = frame.height();
    const int step = qMax(1, (width + maxWidth - 1) / maxWidth);
    const auto format = frame.pixelFormat();
    const bool bgra = format == QVideoFrameFormat::Format_BGRA8888 || format == QVideoFrameFormat::Format_BGRX8888
                      || format == QVideoFrameFormat::Format_BGRA8888_Premultiplied;
    const QVideoFrameFormat surface = frame.surfaceFormat();
    const bool nv12 = format == QVideoFrameFormat::Format_NV12
                      && surface.colorSpace() == QVideoFrameFormat::ColorSpace_BT709
                      && surface.colorRange() != QVideoFrameFormat::ColorRange_Full;

    if ((bgra || nv12) && frame.map(QVideoFrame::ReadOnly)) {
        QImage out(width / step, height / step, QImage::Format_RGB32);
        const uchar* p0 = frame.bits(0);
        const qsizetype stride0 = frame.bytesPerLine(0);
        // Mean of 4 samples per output pixel
        const int a = step / 4, b = step - 1 - step / 4;
        for (int y = 0; y < out.height(); ++y) {
            auto* line = reinterpret_cast<QRgb*>(out.scanLine(y));
            const uchar* rowA = p0 + (y * step + a) * stride0;
            const uchar* rowB = p0 + (y * step + b) * stride0;
            if (bgra) {
                for (int x = 0; x < out.width(); ++x) {
                    const int xa = (x * step + a) * 4, xb = (x * step + b) * 4;
                    auto mean = [&](int c) {
                        return (rowA[xa + c] + rowA[xb + c] + rowB[xa + c] + rowB[xb + c] + 2) / 4;
                    };
                    line[x] = qRgb(mean(2), mean(1), mean(0));
                }
            } else {
                const uchar* chroma = frame.bits(1) + qsizetype((y * step + step / 2) / 2) * frame.bytesPerLine(1);
                for (int x = 0; x < out.width(); ++x) {
                    const int xa = x * step + a, xb = x * step + b, xc = (x * step + step / 2) / 2 * 2;
                    // BT.709, limited range
                    const float luma = 1.16438f * ((rowA[xa] + rowA[xb] + rowB[xa] + rowB[xb]) / 4.0f - 16);
                    const float cb = chroma[xc] - 128.0f, cr = chroma[xc + 1] - 128.0f;
                    auto byte = [](float v) { return int(qBound(0.0f, v + 0.5f, 255.0f)); };
                    line[x] = qRgb(byte(luma + 1.79274f * cr), byte(luma - 0.21325f * cb - 0.53291f * cr),
                                   byte(luma + 2.11240f * cb));
                }
            }
        }
        frame.unmap();
        return out;
    }
    // Other formats: slower, some frames may be dropped
    const QImage image = frame.toImage();
    return image.width() > maxWidth ? image.scaledToWidth(maxWidth, Qt::SmoothTransformation) : image;
}

QString formatTime(qint64 ms) {
    const qint64 s = ms / 1000;
    return QString("%1:%2").arg(s / 60).arg(s % 60, 2, 10, QChar('0'));
}
}

VideoPlayer::VideoPlayer(QWidget* parent)
    : QWidget(parent)
{
    m_video = new QVideoWidget;
    m_lutView = new FrameView;
    m_message = new QLabel;
    m_message->setAlignment(Qt::AlignCenter);
    m_message->setWordWrap(true);
    m_message->setTextFormat(Qt::PlainText);
    m_stack = new QStackedWidget;
    m_stack->addWidget(m_video);
    m_stack->addWidget(m_lutView);
    m_stack->addWidget(m_message);
    m_stack->setMinimumSize(480, 300);

    m_info = new QLabel;
    m_info->setTextFormat(Qt::PlainText);
    m_info->setWordWrap(true);
    m_info->setStyleSheet("color: gray;");
    m_play = new QPushButton(tr("▶ Play"));
    m_slider = new QSlider(Qt::Horizontal);
    m_time = new QLabel;
    m_loop = new QCheckBox(tr("Loop"));
    auto* external = new QPushButton(tr("Open in another app"));

    auto* controls = new QHBoxLayout;
    controls->addWidget(m_play);
    controls->addWidget(m_slider, 1);
    controls->addWidget(m_time);
    controls->addWidget(m_loop);
    controls->addWidget(external);
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->addWidget(m_stack, 1);
    layout->addWidget(m_info);
    layout->addLayout(controls);

    m_player.setVideoOutput(m_video);
    m_frameTimeout.setSingleShot(true);
    m_frameTimeout.setInterval(6000);   // the first frame of a large H.264 file takes ~2 s

    connect(m_play, &QPushButton::clicked, this, &VideoPlayer::togglePlay);
    connect(m_slider, &QSlider::valueChanged, this, [this](int value) {
        // Drag, click or keyboard: updatePosition() blocks this signal
        m_player.setPosition(value);
    });
    connect(m_loop, &QCheckBox::toggled, this, [this](bool on) {
        m_player.setLoops(on ? QMediaPlayer::Infinite : QMediaPlayer::Once);
    });
    connect(external, &QPushButton::clicked, this, [this] {
        m_player.pause();
        if (!m_file.isEmpty()) QDesktopServices::openUrl(QUrl::fromLocalFile(m_file));
    });

    connect(&m_player, &QMediaPlayer::positionChanged, this, &VideoPlayer::updatePosition);
    connect(&m_player, &QMediaPlayer::durationChanged, this, &VideoPlayer::updatePosition);
    connect(&m_player, &QMediaPlayer::playbackStateChanged, this, [this](QMediaPlayer::PlaybackState state) {
        m_play->setText(state == QMediaPlayer::PlayingState ? tr("Pause") : tr("▶ Play"));
        queueRender();   // sharper picture when paused
    });
    connect(&m_player, &QMediaPlayer::errorOccurred, this, [this](QMediaPlayer::Error error, const QString& text) {
        if (error != QMediaPlayer::NoError && !m_file.isEmpty()) showError(text);
    });
    connect(m_video->videoSink(), &QVideoSink::videoFrameChanged, this, [this](const QVideoFrame& frame) {
        if (!frame.isValid()) return;
        m_frameTimeout.stop();
        queueRender();
    });
    connect(&m_frameTimeout, &QTimer::timeout, this, [this] { showError(tr("no picture decoded")); });
}

void VideoPlayer::open(const QString& file, const QString& embeddedLuts) {
    close();
    m_file = file;
    m_embeddedLuts = embeddedLuts;
    m_failed = false;
    updateView();
    m_play->setEnabled(true);
    m_slider->setEnabled(true);
    m_frameTimeout.start();
    m_player.setSource(QUrl::fromLocalFile(file));
    if (!m_failed) m_player.pause();   // shows the first frame
}

void VideoPlayer::close() {
    m_frameTimeout.stop();
    m_file.clear();
    m_player.stop();
    m_player.setSource({});
    m_lutView->setImage({});
    updatePosition();
}

void VideoPlayer::togglePlay() {
    if (m_player.playbackState() == QMediaPlayer::PlayingState) m_player.pause();
    else m_player.play();   // from the start again if the end was reached
}

void VideoPlayer::showError(const QString& reason) {
    m_failed = true;
    m_frameTimeout.stop();
    m_player.stop();
    m_play->setEnabled(false);
    m_slider->setEnabled(false);
    m_message->setText(tr("%1 cannot be played here (%2).\n\nThe macOS player does not read MKV and DNxHR files, "
                          "nor incomplete ones. Try “Open in another app”, or export to ProRes or H.264.")
                           .arg(QFileInfo(m_file).fileName(), reason));
    updateView();
}

void VideoPlayer::setLuts(const QVector<ColorLut>& luts) {
    m_luts = luts;
    updateView();
}

void VideoPlayer::updateView() {
    m_stack->setCurrentWidget(m_failed ? static_cast<QWidget*>(m_message)
                              : lutsShown() ? static_cast<QWidget*>(m_lutView) : m_video);
    if (!m_embeddedLuts.isEmpty())
        m_info->setText(tr("Exported with: %1. Shown as is, the Apply buttons have no effect on it.").arg(m_embeddedLuts));
    else
        m_info->setText(tr("LUTs shown live at reduced quality. This file is not modified; the next export of the film will include them."));
    m_info->setVisible(!m_failed && (!m_embeddedLuts.isEmpty() || lutsShown()));
    queueRender();
}

// At most one pending render, of the latest frame: late frames are dropped, not queued
void VideoPlayer::queueRender() {
    if (m_renderQueued || !lutsShown() || m_failed || m_file.isEmpty()) return;
    m_renderQueued = true;
    QTimer::singleShot(0, this, &VideoPlayer::render);
}

void VideoPlayer::render() {
    m_renderQueued = false;
    if (!lutsShown() || m_failed || m_file.isEmpty()) return;
    const QVideoFrame frame = m_video->videoSink()->videoFrame();
    if (!frame.isValid()) return;
    const bool playing = m_player.playbackState() == QMediaPlayer::PlayingState;
    m_lutView->setImage(ColorLut::apply(m_luts, reducedImage(frame, playing ? 1280 : 2400)));
}

void VideoPlayer::updatePosition() {
    const QSignalBlocker blocker(m_slider);
    m_slider->setRange(0, int(m_player.duration()));
    if (!m_slider->isSliderDown()) m_slider->setValue(int(m_player.position()));
    m_time->setText(tr("%1 / %2").arg(formatTime(m_player.position()), formatTime(m_player.duration())));
}

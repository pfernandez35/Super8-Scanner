#pragma once

#include "ColorLut.h"

#include <QMediaPlayer>
#include <QTimer>
#include <QWidget>

class FrameView;
class QCheckBox;
class QLabel;
class QPushButton;
class QSlider;
class QStackedWidget;
class QVideoWidget;

// Plays an exported video (no sound). The macOS decoder cannot read every export format
// (MKV, DNxHR): a message is shown instead, and the file can be opened in another app.
class VideoPlayer : public QWidget {
    Q_OBJECT

public:
    explicit VideoPlayer(QWidget* parent = nullptr);

    // Paused on the first frame. embeddedLuts: names of the LUTs the video was exported
    // with (empty = none); those videos are shown as they are, not to apply LUTs twice
    void open(const QString& file, const QString& embeddedLuts);
    void close();                     // releases the file
    QString file() const { return m_file; }
    void setLuts(const QVector<ColorLut>& luts);   // shown live, the file is not modified

private:
    void togglePlay();
    void showError(const QString& reason);
    void updatePosition();
    bool lutsShown() const { return !m_luts.isEmpty() && m_embeddedLuts.isEmpty(); }
    void updateView();
    void queueRender();
    void render();

    QMediaPlayer    m_player;
    QString         m_file;
    QTimer          m_frameTimeout;   // some unsupported files give no frame and no error
    bool            m_failed = false;
    QString         m_embeddedLuts;
    QVector<ColorLut> m_luts;
    bool            m_renderQueued = false;
    QStackedWidget* m_stack;
    QVideoWidget*   m_video;          // without LUT: full quality, drawn by the GPU
    FrameView*      m_lutView;        // with LUTs: reduced picture
    QLabel*         m_info;
    QLabel*         m_message;
    QPushButton*    m_play;
    QSlider*        m_slider;
    QLabel*         m_time;
    QCheckBox*      m_loop;
};

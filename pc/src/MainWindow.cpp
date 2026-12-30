#include "MainWindow.h"

#include "ArduinoController.h"
#include "SimulatedCamera.h"
#include "VideoEncoder.h"
#include "VideoPlayer.h"
#ifdef HAVE_CRSDK
#include "SonyCamera.h"
#endif

#include <QApplication>
#include <QCheckBox>
#include <QCloseEvent>
#include <QComboBox>
#include <QCryptographicHash>
#include <QDateTime>
#include <QDesktopServices>
#include <QDir>
#include <QDoubleSpinBox>
#include <QFileDialog>
#include <QFileInfo>
#include <QFontDatabase>
#include <QFormLayout>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QImageReader>
#include <QLabel>
#include <QLineEdit>
#include <QMap>
#include <QMessageBox>
#include <QPainter>
#include <QPlainTextEdit>
#include <QProgressBar>
#include <QPushButton>
#include <QScrollArea>
#include <QSettings>
#include <QSpinBox>
#include <QSplitter>
#include <QStackedWidget>
#include <QStandardPaths>
#include <QStatusBar>
#include <QTabWidget>
#include <QTime>
#include <QToolButton>
#include <QUrl>
#include <QVBoxLayout>

// ---------------------------------------------------------------------------
// Preview: live view or last captured frame, scaled to fit, with a caption
// ---------------------------------------------------------------------------
class PreviewWidget : public QWidget {
public:
    explicit PreviewWidget(QWidget* parent = nullptr) : QWidget(parent) {
        setMinimumSize(480, 360);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    }

    void setImage(const QImage& image, const QString& caption) {
        m_source = image;
        m_image = ColorLut::apply(m_luts, image);
        m_caption = caption;
        update();
    }

    void setLuts(const QVector<ColorLut>& luts) {
        m_luts = luts;
        m_image = ColorLut::apply(m_luts, m_source);
        update();
    }

    void setGuides(bool on) { m_guides = on; update(); }
    void setFlip(Qt::Orientations flip) { m_flip = flip; update(); }

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.fillRect(rect(), QColor(24, 24, 24));
        if (m_image.isNull()) {
            p.setPen(QColor(140, 140, 140));
            p.drawText(rect(), Qt::AlignCenter, tr("No image\nConnect the camera and turn on live view"));
            return;
        }
        const QSize scaled = m_image.size().scaled(size(), Qt::KeepAspectRatio);
        const QRect target(QPoint((width() - scaled.width()) / 2, (height() - scaled.height()) / 2), scaled);
        p.setRenderHint(QPainter::SmoothPixmapTransform);
        // Only the picture is flipped, not the guides nor the caption
        const bool flipH = m_flip & Qt::Horizontal, flipV = m_flip & Qt::Vertical;
        p.save();
        p.translate(flipH ? 2 * target.x() + target.width() : 0, flipV ? 2 * target.y() + target.height() : 0);
        p.scale(flipH ? -1 : 1, flipV ? -1 : 1);
        p.drawImage(target, m_image);
        p.restore();

        if (m_guides) {
            // Centre cross and thirds, to align the frame in the gate
            p.setPen(QPen(QColor(255, 255, 0, 140), 1, Qt::DashLine));
            for (int i = 1; i < 3; ++i) {
                const int x = target.left() + target.width() * i / 3;
                const int y = target.top() + target.height() * i / 3;
                p.drawLine(x, target.top(), x, target.bottom());
                p.drawLine(target.left(), y, target.right(), y);
            }
            p.setPen(QPen(QColor(255, 60, 60, 200), 1));
            const QPoint c = target.center();
            p.drawLine(c.x() - 20, c.y(), c.x() + 20, c.y());
            p.drawLine(c.x(), c.y() - 20, c.x(), c.y() + 20);
        }

        if (!m_caption.isEmpty()) {
            const QRect box = p.fontMetrics().boundingRect(m_caption).adjusted(-8, -4, 8, 4)
                                  .translated(target.topLeft() + QPoint(16, 24));
            p.fillRect(box, QColor(0, 0, 0, 160));
            p.setPen(Qt::white);
            p.drawText(box, Qt::AlignCenter, m_caption);
        }
    }

private:
    QImage  m_source;   // as received
    QImage  m_image;    // with the LUTs
    QVector<ColorLut> m_luts;
    QString m_caption;
    bool    m_guides = false;
    Qt::Orientations m_flip;
};

namespace {

QGroupBox* group(const QString& title, QLayout* layout) {
    auto* box = new QGroupBox(title);
    box->setLayout(layout);
    return box;
}

QLabel* hint(const QString& text) {
    auto* label = new QLabel(text);
    label->setWordWrap(true);
    label->setStyleSheet("color: gray;");
    return label;
}

QString defaultRootDir() {
    return QDir(QStandardPaths::writableLocation(QStandardPaths::MoviesLocation)).filePath("Super8");
}

const QList<Camera::Setting> kSettings = {
    Camera::Setting::FileFormat, Camera::Setting::RawFileType, Camera::Setting::JpegHeifSwitch,
    Camera::Setting::ImageQuality, Camera::Setting::ImageSize,
    Camera::Setting::Iso, Camera::Setting::Aperture,
    Camera::Setting::WhiteBalance, Camera::Setting::ColorTemperature,
};

} // namespace

// ---------------------------------------------------------------------------

MainWindow::MainWindow(QWidget* parent)
    : QMainWindow(parent)
    , m_arduino(new ArduinoController(this))
    , m_scan(new ScanManager(m_arduino, this))
    , m_encoder(new VideoEncoder(this))
{
    setWindowTitle(tr("Super 8 Scanner"));
    resize(1400, 900);

    m_preview = new PreviewWidget;
    m_player = new VideoPlayer;
    m_viewStack = new QStackedWidget;
    m_viewStack->addWidget(m_preview);
    m_viewStack->addWidget(m_player);

    m_showVideo = new QCheckBox(tr("Show video"));
    m_showVideo->setToolTip(tr("Shows the selected video instead of the live view. "
                               "It is hidden during a scan or an encode."));
    m_videoCombo = new QComboBox;
    connect(m_showVideo, &QCheckBox::toggled, this, &MainWindow::updateVideo);
    connect(m_videoCombo, &QComboBox::currentIndexChanged, this, [this] {
        updateVideo();
        detectLuts();   // the folder to search may have changed
    });
    m_videoBar = new QWidget;
    auto* videoRow = new QHBoxLayout(m_videoBar);
    videoRow->setContentsMargins(8, 4, 8, 4);
    videoRow->addWidget(m_showVideo);
    videoRow->addWidget(m_videoCombo, 1);

    auto* view = new QWidget;
    auto* viewLayout = new QVBoxLayout(view);
    viewLayout->setContentsMargins(0, 0, 0, 0);
    viewLayout->setSpacing(0);
    viewLayout->addWidget(m_videoBar);
    viewLayout->addWidget(m_viewStack, 1);

    m_log = new QPlainTextEdit;
    m_log->setReadOnly(true);
    m_log->setMaximumBlockCount(2000);
    m_log->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));

    m_tabs = new QTabWidget;
    m_tabs->addTab(buildConnectionTab(), tr("Connection"));
    m_tabs->addTab(buildMotorTab(), tr("Motor"));
    m_tabs->addTab(buildCameraTab(), tr("Capture"));
    m_tabs->addTab(buildScanTab(), tr("Scan"));
    m_exportPage = buildExportTab();
    m_tabs->addTab(m_exportPage, tr("Export"));
    m_tabs->setMinimumWidth(440);
    connect(m_tabs, &QTabWidget::currentChanged, this, &MainWindow::updateVideo);

    auto* left = new QSplitter(Qt::Vertical);
    left->addWidget(view);
    left->addWidget(m_log);
    left->setStretchFactor(0, 4);
    left->setStretchFactor(1, 1);

    auto* main = new QSplitter(Qt::Horizontal);
    main->addWidget(left);
    main->addWidget(m_tabs);
    main->setStretchFactor(0, 3);
    main->setStretchFactor(1, 1);
    setCentralWidget(main);

    m_statusArduino = new QLabel;
    m_statusCamera = new QLabel;
    m_statusPosition = new QLabel;
    statusBar()->addWidget(m_statusArduino);
    statusBar()->addWidget(m_statusCamera);
    statusBar()->addPermanentWidget(m_statusPosition);

    // Arduino
    connect(m_arduino, &ArduinoController::readyChanged, this, &MainWindow::onArduinoReady);
    connect(m_arduino, &ArduinoController::lineReceived, this, [this](const QString& line) {
        // Continuous mode: one RSP:FRAME per frame, and RSP:OK for every CMD:NEXT
        if (m_scan->isRunning() && (line.startsWith("RSP:FRAME:") || line == "RSP:OK")) return;
        log("Arduino › " + line);
    });
    connect(m_arduino, &ArduinoController::errorReceived, this, [this](const QString& reason) {
        log(tr("Arduino error: %1").arg(reason));
    });
    connect(m_arduino, &ArduinoController::moveFinished, this, [this](long pos) {
        m_statusPosition->setText(tr("Motor position: %1 steps").arg(pos));
    });
    connect(m_arduino, &ArduinoController::statusReceived, this, [this](const QString& state, long pos, int) {
        m_statusPosition->setText(tr("Motor position: %1 steps (%2)").arg(pos).arg(state));
    });
    connect(m_arduino, &ArduinoController::connectionLost, this, [this](const QString& reason) {
        log(tr("Arduino disconnected: %1").arg(reason));
        updateControls();
    });

    // Scan
    connect(m_scan, &ScanManager::stateChanged, this, &MainWindow::onScanStateChanged);
    connect(m_scan, &ScanManager::frameCaptured, this, &MainWindow::onFrameCaptured);
    connect(m_scan, &ScanManager::finished, this, &MainWindow::onScanFinished);
    connect(m_scan, &ScanManager::message, this, &MainWindow::log);
    connect(m_scan, &ScanManager::progress, this, [this](int captured, int total) {
        m_scanProgress->setRange(0, total > 0 ? total : 0);   // 0..0 = busy indicator
        if (total > 0) m_scanProgress->setValue(captured);
    });

    // Encoder
    connect(m_encoder, &VideoEncoder::progress, m_encodeProgress, &QProgressBar::setValue);
    connect(m_encoder, &VideoEncoder::logMessage, this, &MainWindow::log);
    connect(m_encoder, &VideoEncoder::finished, this, &MainWindow::onEncodingFinished);

    m_liveViewTimer.setInterval(66);   // ~15 fps is enough for framing and focus
    connect(&m_liveViewTimer, &QTimer::timeout, this, &MainWindow::pollLiveView);

    loadSettings();
    refreshPorts();
    refreshCameras();
    onFilmChanged();
    updateControls();
    log(tr("Ready. FFmpeg: %1").arg(VideoEncoder::ffmpegPath().isEmpty() ? tr("not found") : VideoEncoder::ffmpegPath()));
    const QString rawTool = VideoEncoder::developerDescription(VideoEncoder::Source::Raw);
    log(tr("RAW development: %1").arg(rawTool.isEmpty() ? tr("no tool found") : rawTool)
        + (rawTool.contains("dcraw_emu") ? QString() : tr(" — recommended: brew install libraw")));
}

MainWindow::~MainWindow() {
    m_liveViewTimer.stop();
    m_encoder->cancel();
    if (m_camera) m_camera->close();
    m_arduino->close();
}

void MainWindow::closeEvent(QCloseEvent* event) {
    if (m_scan->isRunning() || m_encoder->isRunning()) {
        const auto answer = QMessageBox::question(this, tr("Quit"),
            tr("A scan or an encode is running. Quit anyway?"));
        if (answer != QMessageBox::Yes) { event->ignore(); return; }
    }
    saveSettings();
    event->accept();
}

// ---------------------------------------------------------------------------
// Tabs
// ---------------------------------------------------------------------------

QWidget* MainWindow::buildConnectionTab() {
    m_portCombo = new QComboBox;
    m_portRefresh = new QPushButton(tr("Refresh"));
    m_arduinoButton = new QPushButton;
    connect(m_portRefresh, &QPushButton::clicked, this, &MainWindow::refreshPorts);
    connect(m_arduinoButton, &QPushButton::clicked, this, &MainWindow::toggleArduino);

    auto* portRow = new QHBoxLayout;
    portRow->addWidget(m_portCombo, 1);
    portRow->addWidget(m_portRefresh);
    auto* arduinoLayout = new QVBoxLayout;
    arduinoLayout->addLayout(portRow);
    arduinoLayout->addWidget(m_arduinoButton);

    m_cameraCombo = new QComboBox;
    m_cameraRefresh = new QPushButton(tr("Search"));
    m_cameraButton = new QPushButton;
    connect(m_cameraRefresh, &QPushButton::clicked, this, [this] { refreshCameras(true); });
    connect(m_cameraButton, &QPushButton::clicked, this, &MainWindow::toggleCamera);

    auto* camRow = new QHBoxLayout;
    camRow->addWidget(m_cameraCombo, 1);
    camRow->addWidget(m_cameraRefresh);
    auto* cameraLayout = new QVBoxLayout;
    cameraLayout->addLayout(camRow);
    cameraLayout->addWidget(m_cameraButton);
    cameraLayout->addWidget(hint(tr("FX2: Network › PC Remote Function › PC Remote = On, "
                                    "connection method USB, then plug in the USB-C cable.")));

    auto* page = new QWidget;
    auto* layout = new QVBoxLayout(page);
    layout->addWidget(group(tr("Arduino (TB6600)"), arduinoLayout));
    layout->addWidget(group(tr("Camera"), cameraLayout));
    layout->addStretch();
    return page;
}

QWidget* MainWindow::buildMotorTab() {
    m_frameSteps = new QSpinBox;
    m_frameSteps->setRange(1, 1000000);
    m_frameSteps->setSuffix(tr(" steps"));
    m_speed = new QDoubleSpinBox;
    m_speed->setRange(1, 20000);
    m_speed->setDecimals(0);
    m_speed->setSuffix(tr(" steps/s"));
    m_accel = new QDoubleSpinBox;
    m_accel->setRange(1, 100000);
    m_accel->setDecimals(0);
    m_accel->setSuffix(tr(" steps/s²"));
    m_driverEnabled = new QCheckBox(tr("Driver enabled (motor holds position)"));
    m_driverEnabled->setChecked(true);

    for (auto* spin : { static_cast<QAbstractSpinBox*>(m_frameSteps), static_cast<QAbstractSpinBox*>(m_speed),
                        static_cast<QAbstractSpinBox*>(m_accel) })
        connect(spin, &QAbstractSpinBox::editingFinished, this, &MainWindow::pushMotorSettings);
    connect(m_driverEnabled, &QCheckBox::toggled, this, [this](bool on) {
        if (m_arduino->isReady()) m_arduino->setDriverEnabled(on);
    });

    auto* settings = new QFormLayout;
    settings->addRow(tr("Steps per frame"), m_frameSteps);
    settings->addRow(tr("Max speed"), m_speed);
    settings->addRow(tr("Acceleration"), m_accel);
    settings->addRow(m_driverEnabled);

    auto button = [this](const QString& text, auto&& slot) {
        auto* b = new QPushButton(text);
        connect(b, &QPushButton::clicked, this, slot);
        return b;
    };

    m_jogSteps = new QSpinBox;
    m_jogSteps->setRange(1, 1000000);
    m_jogSteps->setValue(10);
    m_jogSteps->setSuffix(tr(" steps"));

    auto* jog = new QGridLayout;
    jog->addWidget(button(tr("◀ −1 frame"), [this] { m_arduino->advanceFrames(-1); }), 0, 0);
    jog->addWidget(button(tr("+1 frame ▶"), [this] { m_arduino->advanceFrames(1); }), 0, 1);
    jog->addWidget(button(tr("◀◀ −10 frames"), [this] { m_arduino->advanceFrames(-10); }), 1, 0);
    jog->addWidget(button(tr("+10 frames ▶▶"), [this] { m_arduino->advanceFrames(10); }), 1, 1);
    jog->addWidget(m_jogSteps, 2, 0, 1, 2);
    jog->addWidget(button(tr("◀ Back"), [this] { m_arduino->step(-m_jogSteps->value()); }), 3, 0);
    jog->addWidget(button(tr("Forward ▶"), [this] { m_arduino->step(m_jogSteps->value()); }), 3, 1);
    jog->addWidget(button(tr("Go to zero"), [this] { m_arduino->home(); }), 4, 0);
    jog->addWidget(button(tr("Set zero here"), [this] { m_arduino->zero(); }), 4, 1);
    jog->addWidget(button(tr("Position?"), [this] { m_arduino->requestStatus(); }), 5, 0);
    auto* stop = button(tr("STOP"), [this] { m_arduino->stop(); });
    stop->setStyleSheet("font-weight: bold; color: #c62828;");
    jog->addWidget(stop, 5, 1);

    m_motorBox = new QWidget;
    auto* boxLayout = new QVBoxLayout(m_motorBox);
    boxLayout->setContentsMargins(0, 0, 0, 0);
    boxLayout->addWidget(group(tr("Settings"), settings));
    boxLayout->addWidget(group(tr("Manual move"), jog));
    boxLayout->addWidget(hint(tr("Tune “Steps per frame” until “+1 frame” advances exactly one frame "
                                 "(check with live view and the framing guides). "
                                 "The scanner's rotary encoder keeps working alongside.")));

    auto* page = new QWidget;
    auto* layout = new QVBoxLayout(page);
    layout->addWidget(m_motorBox);
    layout->addStretch();
    return page;
}

QWidget* MainWindow::buildCameraTab() {
    m_liveView = new QCheckBox(tr("Live view"));
    m_liveView->setChecked(true);
    connect(m_liveView, &QCheckBox::toggled, this, [this](bool on) {
        if (on && m_camera && m_camera->isOpen()) m_liveViewTimer.start();
        else m_liveViewTimer.stop();
    });
    auto* guides = new QCheckBox(tr("Framing guides"));
    connect(guides, &QCheckBox::toggled, this, [this](bool on) { m_preview->setGuides(on); });
    auto* view = new QVBoxLayout;
    view->addWidget(m_liveView);
    view->addWidget(guides);

    auto* formatForm = new QFormLayout;
    auto* exposureForm = new QFormLayout;
    for (Camera::Setting s : kSettings) {
        auto* combo = new QComboBox;
        m_settingCombos[s] = combo;
        connect(combo, &QComboBox::activated, this, [this, s] { applyCameraSetting(s); });
        (Camera::isCaptureFormat(s) ? formatForm : exposureForm)->addRow(Camera::settingName(s), combo);
    }
    m_captureSummary = new QLabel;
    m_captureSummary->setWordWrap(true);
    formatForm->addRow(m_captureSummary);

    auto* refresh = new QPushButton(tr("Reload from camera"));
    connect(refresh, &QPushButton::clicked, this, &MainWindow::refreshCameraSettings);
    auto* test = new QPushButton(tr("Test shot"));
    connect(test, &QPushButton::clicked, this, &MainWindow::takeTestShot);
    auto* buttons = new QHBoxLayout;
    buttons->addWidget(refresh);
    buttons->addWidget(test);

    m_cameraBox = new QWidget;
    auto* boxLayout = new QVBoxLayout(m_cameraBox);
    boxLayout->setContentsMargins(0, 0, 0, 0);
    boxLayout->addWidget(group(tr("View"), view));
    boxLayout->addWidget(group(tr("Capture format (files saved for every frame)"), formatForm));
    boxLayout->addWidget(group(tr("Exposure"), exposureForm));
    boxLayout->addLayout(buttons);
    boxLayout->addWidget(hint(tr("For a consistent scan: M mode, manual focus, fixed white balance "
                                 "(choosing a Color Temperature switches White Balance to Color Temp./Filter). "
                                 "Uncompressed or Lossless Comp RAW keeps every frame lossless; "
                                 "the video format is chosen later, in the Export tab.")));

    auto* page = new QWidget;
    auto* layout = new QVBoxLayout(page);
    layout->addWidget(m_cameraBox);
    layout->addStretch();
    return page;
}

QWidget* MainWindow::buildScanTab() {
    m_rootDir = new QLineEdit;
    auto* browse = new QPushButton(tr("…"));
    connect(browse, &QPushButton::clicked, this, [this] {
        const QString dir = QFileDialog::getExistingDirectory(this, tr("Projects folder"), m_rootDir->text());
        if (!dir.isEmpty()) { m_rootDir->setText(dir); onFilmChanged(); }
    });
    auto* rootRow = new QHBoxLayout;
    rootRow->addWidget(m_rootDir, 1);
    rootRow->addWidget(browse);

    m_filmName = new QLineEdit;
    m_filmName->setPlaceholderText(tr("e.g. holidays_1975"));
    // On macOS, clicking a tab or a button does not take the focus, so editingFinished may
    // come late: also refresh shortly after the last key press
    m_filmEditTimer.setSingleShot(true);
    m_filmEditTimer.setInterval(400);
    connect(&m_filmEditTimer, &QTimer::timeout, this, &MainWindow::updateStartIndex);
    for (QLineEdit* edit : { m_rootDir, m_filmName }) {
        connect(edit, &QLineEdit::textEdited, &m_filmEditTimer, qOverload<>(&QTimer::start));
        connect(edit, &QLineEdit::editingFinished, this, &MainWindow::onFilmChanged);
    }

    m_totalFrames = new QSpinBox;
    m_totalFrames->setRange(0, 1000000);
    m_totalFrames->setSpecialValueText(tr("until stopped"));
    m_startIndex = new QSpinBox;
    m_startIndex->setRange(1, 999999);
    m_startIndex->setToolTip(tr("Filled in from the frames already in the folder, to resume a scan."));
    m_settleMs = new QSpinBox;
    m_settleMs->setRange(0, 10000);
    m_settleMs->setSingleStep(50);
    m_settleMs->setSuffix(" ms");
    m_settleMs->setToolTip(tr("Wait after each advance (or each new frame in continuous mode) "
                              "so the film settles before the shot."));

    m_scanMode = new QComboBox;
    m_scanMode->addItem(tr("Stop and go"), false);
    m_scanMode->addItem(tr("Continuous (intermittent transport)"), true);
    m_scanMode->setToolTip(tr("Continuous: the motor never stops. The Arduino reports every new frame, "
                              "the frame is shot while the film stands still, and the motor waits only "
                              "if the camera has not finished."));
    m_holdPercent = new QSpinBox;
    m_holdPercent->setRange(5, 95);
    m_holdPercent->setSuffix(tr(" % of a frame"));
    m_holdPercent->setToolTip(tr("With “Wait for the camera”: if the camera is late, the motor waits this far "
                                 "into the frame cycle. Keep it before the point where the claw starts moving the film."));
    m_waitForCamera = new QCheckBox(tr("Wait for the camera (never skip a frame)"));
    m_waitForCamera->setToolTip(tr("Off: the motor never slows down; if the camera is slower than the motor, "
                                   "film frames are skipped and reported.\nOn: the motor brakes at the hold "
                                   "point until the camera has finished."));
    m_trigger = new QComboBox;
    m_trigger->addItem(tr("Arduino step count"), int(ScanManager::Trigger::StepCount));
    m_trigger->addItem(tr("Live view: film jump detection"), int(ScanManager::Trigger::LiveView));
    m_trigger->setToolTip(tr("Continuous mode: what times each shot.\n"
                             "Step count: every “Steps per frame” motor steps (drifts if that value is not exact).\n"
                             "Live view: the picture moves, then stands still → shot. No drift; the step count "
                             "is only a safety net. Keep the camera's live view on."));
    auto updateModeControls = [this] {
        const bool continuous = m_scanMode->currentData().toBool();
        const bool live = m_trigger->currentData().toInt() == int(ScanManager::Trigger::LiveView);
        m_trigger->setEnabled(continuous);
        m_waitForCamera->setEnabled(continuous && !live);
        m_holdPercent->setEnabled(continuous && !live && m_waitForCamera->isChecked());
    };
    connect(m_scanMode, &QComboBox::currentIndexChanged, this, updateModeControls);
    connect(m_trigger, &QComboBox::currentIndexChanged, this, updateModeControls);
    connect(m_waitForCamera, &QCheckBox::toggled, this, updateModeControls);

    auto* form = new QFormLayout;
    form->addRow(tr("Folder"), rootRow);
    form->addRow(tr("Film name"), m_filmName);
    form->addRow(tr("Frames to scan"), m_totalFrames);
    form->addRow(tr("First frame #"), m_startIndex);
    form->addRow(tr("Settle time"), m_settleMs);
    form->addRow(tr("Mode"), m_scanMode);
    form->addRow(tr("Frame trigger"), m_trigger);
    form->addRow(QString(), m_waitForCamera);
    form->addRow(tr("Hold point"), m_holdPercent);
    m_scanSettingsBox = group(tr("Scan"), form);

    m_startButton = new QPushButton(tr("▶ Start"));
    m_pauseButton = new QPushButton(tr("Pause"));
    m_stopButton = new QPushButton(tr("■ Stop"));
    connect(m_startButton, &QPushButton::clicked, this, &MainWindow::startScan);
    connect(m_pauseButton, &QPushButton::clicked, this, [this] {
        if (m_scan->state() == ScanManager::State::Paused) m_scan->resume();
        else m_scan->pause();
    });
    connect(m_stopButton, &QPushButton::clicked, m_scan, &ScanManager::stop);

    auto* buttons = new QHBoxLayout;
    buttons->addWidget(m_startButton);
    buttons->addWidget(m_pauseButton);
    buttons->addWidget(m_stopButton);
    m_scanProgress = new QProgressBar;
    m_scanProgress->setValue(0);
    m_scanInfo = new QLabel;
    m_scanInfo->setWordWrap(true);
    auto* run = new QVBoxLayout;
    run->addLayout(buttons);
    run->addWidget(m_scanProgress);
    run->addWidget(m_scanInfo);

    auto* page = new QWidget;
    auto* layout = new QVBoxLayout(page);
    layout->addWidget(m_scanSettingsBox);
    layout->addWidget(group(tr("Acquisition"), run));
    layout->addStretch();
    return page;
}

QWidget* MainWindow::buildExportTab() {
    m_framesInfo = new QLabel;
    m_framesInfo->setWordWrap(true);

    m_fps = new QComboBox;
    m_fps->addItem(tr("16 fps (Standard 8)"), 16.0);
    m_fps->addItem(tr("18 fps (Super 8)"), 18.0);
    m_fps->addItem(tr("24 fps (Super 8 sound)"), 24.0);
    m_fps->addItem(tr("25 fps"), 25.0);
    m_source = new QComboBox;
    for (auto source : { VideoEncoder::Source::Auto, VideoEncoder::Source::Raw, VideoEncoder::Source::Tiff,
                         VideoEncoder::Source::Heif, VideoEncoder::Source::Jpeg })
        m_source->addItem(VideoEncoder::sourceLabel(source), int(source));
    m_source->setToolTip(tr("Captured files the video is made from. RAW and HEIF are first converted "
                            "to 16-bit TIFF (frames_tiff folder) so no precision is lost before encoding."));
    m_format = new QComboBox;
    for (const auto& preset : VideoEncoder::presets())
        m_format->addItem(preset.label, preset.id);
    m_orientation = new QComboBox;
    m_orientation->addItem(tr("As shot"), 0);
    m_orientation->addItem(tr("Flip vertically (upside down)"), int(Qt::Vertical));
    m_orientation->addItem(tr("Flip horizontally (mirror)"), int(Qt::Horizontal));
    m_orientation->addItem(tr("Rotate 180°"), int(Qt::Horizontal | Qt::Vertical));
    m_orientation->setToolTip(tr("Applied to the preview and to the video. The captured files are never modified."));
    connect(m_orientation, &QComboBox::currentIndexChanged, this, [this] {
        m_preview->setFlip(Qt::Orientations::fromInt(m_orientation->currentData().toInt()));
    });
    m_autoEncode = new QCheckBox(tr("Encode automatically when the scan ends"));

    m_encodeButton = new QPushButton(tr("Encode video"));
    connect(m_encodeButton, &QPushButton::clicked, this, [this] {
        if (m_encoder->isRunning()) m_encoder->cancel();
        else startEncoding();
    });
    auto* openFolder = new QPushButton(tr("Open film folder"));
    connect(openFolder, &QPushButton::clicked, this, [this] {
        QDir().mkpath(projectDir());
        QDesktopServices::openUrl(QUrl::fromLocalFile(projectDir()));
    });
    m_encodeProgress = new QProgressBar;
    m_encodeProgress->setValue(0);

    auto* form = new QFormLayout;
    form->addRow(tr("Frames"), m_framesInfo);
    form->addRow(tr("Frame rate"), m_fps);
    form->addRow(tr("Source"), m_source);
    form->addRow(tr("Video format"), m_format);
    form->addRow(tr("Orientation"), m_orientation);
    form->addRow(m_autoEncode);

    auto* run = new QVBoxLayout;
    run->addWidget(m_encodeButton);
    run->addWidget(m_encodeProgress);
    run->addWidget(openFolder);

    auto* page = new QWidget;
    auto* layout = new QVBoxLayout(page);
    layout->addWidget(group(tr("Video"), form));
    auto* lutLayout = new QVBoxLayout;
    lutLayout->addWidget(buildLutList());
    layout->addWidget(group(tr("LUTs (applied from top to bottom)"), lutLayout));
    layout->addWidget(group(tr("Encode"), run));

    m_otherVideoLabel = new QLabel;
    m_otherVideoLabel->setWordWrap(true);
    m_otherVideoLabel->setTextFormat(Qt::PlainText);
    m_otherVideoChoose = new QPushButton(tr("Choose…"));
    m_otherVideoChoose->setToolTip(tr("Shows any video file in the player, with the applied LUTs. "
                                      "“Encode video” still uses the frames of the film."));
    m_otherVideoClear = new QPushButton(tr("Remove"));
    connect(m_otherVideoChoose, &QPushButton::clicked, this, [this] {
        const QString dir = m_otherVideo.isEmpty() ? projectDir() : QFileInfo(m_otherVideo).absolutePath();
        const QString file = QFileDialog::getOpenFileName(this, tr("Choose a video"), dir,
            tr("Videos (*.mov *.mp4 *.m4v *.mkv *.avi);;All files (*)"));
        if (!file.isEmpty()) openOtherVideo(file);
    });
    connect(m_otherVideoClear, &QPushButton::clicked, this, [this] { openOtherVideo({}); });
    auto* otherVideo = new QHBoxLayout;
    otherVideo->addWidget(m_otherVideoLabel, 1);
    otherVideo->addWidget(m_otherVideoChoose);
    otherVideo->addWidget(m_otherVideoClear);
    layout->addWidget(group(tr("View another video"), otherVideo));
    layout->addWidget(hint(tr("Lossless end to end: RAW Uncompressed or Lossless Comp at capture, "
                              "RAW source, then FFV1 RGB 16-bit (archive) or Apple ProRes 4444 XQ (editing).")));
    layout->addStretch();
    return page;
}

void MainWindow::loadSettings() {
    QSettings s;
    m_frameSteps->setValue(s.value("motor/frameSteps", 200).toInt());
    m_speed->setValue(s.value("motor/speed", 500).toDouble());
    m_accel->setValue(s.value("motor/accel", 800).toDouble());
    m_rootDir->setText(s.value("scan/rootDir", defaultRootDir()).toString());
    m_filmName->setText(s.value("scan/filmName", "film_01").toString());
    m_settleMs->setValue(s.value("scan/settleMs", 300).toInt());
    m_scanMode->setCurrentIndex(s.value("scan/continuous", false).toBool() ? 1 : 0);
    m_holdPercent->setValue(s.value("scan/holdPercent", 50).toInt());
    m_waitForCamera->setChecked(s.value("scan/waitForCamera", false).toBool());
    m_trigger->setCurrentIndex(qMax(0, m_trigger->findData(s.value("scan/trigger", 0).toInt())));
    m_scanMode->currentIndexChanged(m_scanMode->currentIndex());   // refresh enabled states
    m_fps->setCurrentIndex(qMax(0, m_fps->findData(s.value("export/fps", 18.0).toDouble())));
    m_source->setCurrentIndex(qMax(0, m_source->findData(s.value("export/source", 0).toInt())));
    m_format->setCurrentIndex(qMax(0, m_format->findData(s.value("export/format", "h264_420").toString())));
    // The camera sees the film upside down (not rotated: a rotation would mirror the picture)
    m_orientation->setCurrentIndex(qMax(0, m_orientation->findData(s.value("export/flip", int(Qt::Vertical)).toInt())));
    auto restoreLut = [this](const QString& file, const QByteArray& hash, bool applied, bool detected) {
        LutEntry entry;
        entry.detected = detected;
        entry.file = file;
        loadLut(entry);
        if (entry.hash.isEmpty()) entry.hash = hash;   // missing file
        entry.applied = applied;
        if (applied && entry.lut.isNull())
            log(tr("⚠ LUT %1: %2. Add it again, turn it off or remove it before encoding.").arg(file, entry.error));
        m_luts << entry;
    };
    if (s.contains("export/luts/size")) {
        const int count = s.beginReadArray("export/luts");
        for (int i = 0; i < count; ++i) {
            s.setArrayIndex(i);
            restoreLut(s.value("file").toString(), s.value("hash").toByteArray(), s.value("applied").toBool(),
                       s.value("detected", true).toBool());
        }
        s.endArray();
    } else {
        // Former settings: one LUT of each type
        for (const char* key : { "export/ilut", "export/lut", "export/olut" }) {
            const QString file = s.value(key).toString();
            if (!file.isEmpty()) restoreLut(file, {}, s.value(QString(key) + "Applied", true).toBool(), false);
        }
    }
    rebuildLutRows();
    openOtherVideo({});
    m_autoEncode->setChecked(s.value("export/auto", true).toBool());
}

void MainWindow::saveSettings() {
    QSettings s;
    s.setValue("arduino/port", m_portCombo->currentData().toString());
    s.setValue("motor/frameSteps", m_frameSteps->value());
    s.setValue("motor/speed", m_speed->value());
    s.setValue("motor/accel", m_accel->value());
    s.setValue("scan/rootDir", m_rootDir->text());
    s.setValue("scan/filmName", m_filmName->text());
    s.setValue("scan/settleMs", m_settleMs->value());
    s.setValue("scan/continuous", m_scanMode->currentData().toBool());
    s.setValue("scan/holdPercent", m_holdPercent->value());
    s.setValue("scan/waitForCamera", m_waitForCamera->isChecked());
    s.setValue("scan/trigger", m_trigger->currentData());
    s.setValue("export/fps", m_fps->currentData());
    s.setValue("export/source", m_source->currentData());
    s.setValue("export/format", m_format->currentData());
    s.setValue("export/flip", m_orientation->currentData());
    s.remove("export/ignoredLuts");   // no longer saved
    s.remove("export/luts");
    s.beginWriteArray("export/luts", int(m_luts.size()));
    for (int i = 0; i < int(m_luts.size()); ++i) {
        s.setArrayIndex(i);
        s.setValue("file", m_luts[i].file);
        s.setValue("hash", m_luts[i].hash);
        s.setValue("applied", m_luts[i].applied);
        s.setValue("detected", m_luts[i].detected);
    }
    s.endArray();
    s.setValue("export/auto", m_autoEncode->isChecked());
}

// ---------------------------------------------------------------------------
// Arduino
// ---------------------------------------------------------------------------

void MainWindow::refreshPorts() {
    const QString previous = m_portCombo->count() ? m_portCombo->currentData().toString()
                                                  : QSettings().value("arduino/port").toString();
    m_portCombo->clear();
    for (const auto& port : ArduinoController::availablePorts()) {
        const QString label = port.description.isEmpty() ? port.name : QString("%1 — %2").arg(port.name, port.description);
        m_portCombo->addItem(label, port.name);
    }
    int index = m_portCombo->findData(previous);
    if (index < 0) {
        // Prefer something that looks like an Arduino
        for (int i = 0; i < m_portCombo->count() && index < 0; ++i)
            if (m_portCombo->itemData(i).toString().contains("usbmodem") || m_portCombo->itemData(i).toString().contains("usbserial"))
                index = i;
    }
    if (index >= 0) m_portCombo->setCurrentIndex(index);
    updateControls();
}

void MainWindow::toggleArduino() {
    if (m_arduino->isOpen()) {
        m_arduino->close();
        log(tr("Arduino disconnected"));
    } else {
        const QString port = m_portCombo->currentData().toString();
        if (port.isEmpty()) { log(tr("No serial port selected")); return; }
        QString error;
        if (m_arduino->open(port, &error)) log(tr("Port %1 open, waiting for the Arduino to boot…").arg(port));
        else log(tr("Could not open %1: %2").arg(port, error));
    }
    updateControls();
}

void MainWindow::onArduinoReady(bool ready) {
    if (ready) {
        log(tr("Arduino ready"));
        pushMotorSettings();
        m_arduino->requestStatus();
    }
    updateControls();
}

void MainWindow::pushMotorSettings() {
    if (!m_arduino->isReady()) return;
    m_arduino->setSpeed(m_speed->value());
    m_arduino->setAcceleration(m_accel->value());
    m_arduino->setFrameSteps(m_frameSteps->value());
    m_arduino->setHoldSteps(m_frameSteps->value() * m_holdPercent->value() / 100);
    m_arduino->setDriverEnabled(m_driverEnabled->isChecked());
}

// ---------------------------------------------------------------------------
// Camera
// ---------------------------------------------------------------------------

void MainWindow::refreshCameras(bool thorough) {
    // Keep the connected camera, drop the others
    for (Camera* cam : std::as_const(m_cameras)) {
        if (cam != m_camera.data()) cam->deleteLater();
    }
    m_cameras.clear();
    if (m_camera) m_cameras << m_camera.data();

    auto addCamera = [this](Camera* cam) {
        m_cameras << cam;
        connect(cam, &Camera::connectedChanged, this, [this, cam](bool c) { if (cam == m_camera) onCameraConnected(c); });
        connect(cam, &Camera::errorOccurred, this, [this](const QString& msg) { log(msg); updateControls(); });
        connect(cam, &Camera::logMessage, this, &MainWindow::log);
        connect(cam, &Camera::captured, this, &MainWindow::onCameraCaptured);
        connect(cam, &Camera::captureFailed, this, [this](const QString& msg) {
            if (m_testShotPending) { m_testShotPending = false; log(tr("Test shot failed: %1").arg(msg)); }
        });
        connect(cam, &Camera::settingsChanged, this, [this, cam] {
            if (cam == m_camera && !m_scan->isRunning()) QTimer::singleShot(200, this, &MainWindow::refreshCameraSettings);
        });
    };

    if (!m_camera || !qobject_cast<SimulatedCamera*>(m_camera.data()))
        addCamera(new SimulatedCamera(this));

#ifdef HAVE_CRSDK
    QApplication::setOverrideCursor(Qt::WaitCursor);
    QString error;
    const auto found = SonyCamera::discover(this, &error, thorough);
    QApplication::restoreOverrideCursor();
    for (SonyCamera* cam : found) {
        if (m_camera && cam->displayName() == m_camera->displayName()) { delete cam; continue; }
        addCamera(cam);
    }
    log(found.isEmpty() ? error : tr("%n Sony camera(s) found", "", int(found.size())));
#else
    log(tr("Built without the Sony SDK: only the simulated camera is available."));
#endif

    m_cameraCombo->clear();
    for (int i = 0; i < m_cameras.size(); ++i)
        m_cameraCombo->addItem(m_cameras[i]->displayName(), i);
    // Pick the real camera by default when there is one
    m_cameraCombo->setCurrentIndex(m_camera ? m_cameras.indexOf(m_camera.data()) : m_cameras.size() - 1);
    updateControls();
}

void MainWindow::toggleCamera() {
    if (m_camera && m_camera->isOpen()) {
        m_liveViewTimer.stop();
        m_camera->close();
        updateControls();
        return;
    }
    const int index = m_cameraCombo->currentData().toInt();
    if (index < 0 || index >= m_cameras.size()) return;
    m_camera = m_cameras[index];
    m_scan->setCamera(m_camera);
    m_cameraButton->setEnabled(false);
    m_cameraButton->setText(tr("Connecting…"));
    m_camera->open();
}

void MainWindow::onCameraConnected(bool connected) {
    if (connected) {
        log(tr("Camera ready: %1").arg(m_camera->displayName()));
        refreshCameraSettings();
        if (m_liveView->isChecked()) m_liveViewTimer.start();
    } else {
        m_liveViewTimer.stop();
        log(tr("Camera disconnected"));
    }
    updateControls();
}

void MainWindow::refreshCameraSettings() {
    if (!m_camera || !m_camera->isOpen()) return;
    QMap<Camera::Setting, QString> current;
    for (Camera::Setting s : kSettings) {
        QComboBox* combo = m_settingCombos[s];
        const auto state = m_camera->setting(s);
        combo->clear();
        for (const auto& opt : state.options)
            combo->addItem(opt.label, QVariant::fromValue(opt.value));
        combo->setCurrentIndex(combo->findData(QVariant::fromValue(state.current)));
        combo->setEnabled(state.supported && state.writable && state.options.size() > 1);
        if (!state.supported) combo->addItem(tr("Not available"));
        else if (!state.writable) combo->setToolTip(tr("Read-only right now on the camera"));
        current[s] = combo->currentText();
        if (state.supported && state.options.size() <= 1)
            log(tr("%1: the camera only offers “%2” right now").arg(Camera::settingName(s), combo->currentText()));
    }

    // What each frame will produce
    const QString format = current[Camera::Setting::FileFormat];
    QStringList files;
    if (format.contains("RAW"))
        files << tr("%1 — RAW, %2").arg(qobject_cast<SimulatedCamera*>(m_camera.data()) ? ".TIF (simulated)" : ".ARW",
                                        current[Camera::Setting::RawFileType]);
    const bool heif = format.contains("HEIF") || (format == "JPEG" && current[Camera::Setting::JpegHeifSwitch].startsWith("HEIF"));
    if (heif || format.contains("JPEG"))
        files << tr("%1 — %2, %3, size %4").arg(heif ? ".HIF" : ".JPG",
                                                 heif ? current[Camera::Setting::JpegHeifSwitch] : QString("JPEG"),
                                                 current[Camera::Setting::ImageQuality], current[Camera::Setting::ImageSize]);
    m_captureSummary->setText(files.isEmpty() ? QString() : tr("Each frame: %1").arg(files.join(" + ")));
}

void MainWindow::applyCameraSetting(Camera::Setting s) {
    if (!m_camera || !m_camera->isOpen()) return;
    QString error;
    const quint64 value = m_settingCombos[s]->currentData().toULongLong();
    if (!m_camera->setSetting(s, value, &error)) log(error);
    QTimer::singleShot(300, this, &MainWindow::refreshCameraSettings);
}

void MainWindow::takeTestShot() {
    if (!m_camera || !m_camera->isOpen() || m_scan->isRunning()) return;
    const QString dir = QDir(projectDir()).filePath("tests");
    QDir().mkpath(dir);
    m_camera->setOutputDirectory(dir);
    m_testShotPending = true;
    log(tr("Test shot…"));
    m_camera->capture();
}

void MainWindow::onCameraCaptured(const QStringList& files) {
    if (!m_testShotPending || m_scan->isRunning()) return;
    m_testShotPending = false;
    QString preview = files.value(0);
    for (const QString& f : files)
        if (!f.endsWith(".arw", Qt::CaseInsensitive)) preview = f;
    log(tr("Test shot: %1").arg(files.join(", ")));
    m_liveView->setChecked(false);   // keep the shot on screen
    showImageFile(preview, tr("Test shot — %1").arg(QFileInfo(preview).fileName()));
}

void MainWindow::pollLiveView() {
    if (!m_camera || !m_camera->isOpen() || m_scan->isRunning() || m_viewStack->currentWidget() != m_preview) return;
    const QImage frame = m_camera->grabLiveView();
    if (!frame.isNull()) m_preview->setImage(frame, tr("Live view"));
}

// ---------------------------------------------------------------------------
// Scan & export
// ---------------------------------------------------------------------------

QString MainWindow::projectDir() const {
    QString name = m_filmName->text().trimmed();
    if (name.isEmpty()) name = "film";
    return QDir(m_rootDir->text().trimmed()).filePath(name);
}

QString MainWindow::framesDir() const {
    return QDir(projectDir()).filePath("frames");
}

// If the folder is itself a film (it has frames), selects that film instead of looking
// for another one inside it
void MainWindow::onFilmChanged() {
    m_filmEditTimer.stop();
    if (m_scan->isRunning()) return;
    const QString path = m_rootDir->text().trimmed();
    if (!path.isEmpty()) {
        const QDir dir(QDir::cleanPath(path));
        const bool isFilm = dir.exists("frames")
                            || (dir.dirName() == "frames" && !dir.entryList({ "frame_*" }, QDir::Files).isEmpty());
        if (isFilm && !QDir(framesDir()).exists()) {
            // The frames folder itself may have been chosen
            const QFileInfo film(dir.dirName() == "frames" ? QFileInfo(dir.absolutePath()).absolutePath()
                                                           : dir.absolutePath());
            m_rootDir->setText(film.absolutePath());
            m_filmName->setText(film.fileName());
            log(tr("Film folder selected: %1").arg(projectDir()));
        }
    }
    updateStartIndex();
}

void MainWindow::updateStartIndex() {
    if (m_scan->isRunning()) return;
    refreshVideos();
    detectLuts();
    const int next = ScanManager::nextFrameIndex(framesDir());
    m_startIndex->setValue(next);
    m_scanInfo->setText(next > 1 ? tr("%1 frame(s) already in this film: the scan will continue after them.").arg(next - 1)
                                 : tr("New film."));

    // Files per type, for the Export tab
    QMap<QString, int> counts;
    for (const QString& f : QDir(framesDir()).entryList({ "frame_*" }, QDir::Files))
        ++counts[QFileInfo(f).suffix().toUpper()];
    QStringList parts;
    for (auto it = counts.cbegin(); it != counts.cend(); ++it)
        parts << QString("%1 × .%2").arg(it.value()).arg(it.key());
    m_framesInfo->setText(parts.isEmpty() ? tr("No frames yet") : parts.join(", "));
}

void MainWindow::startScan() {
    const int next = ScanManager::nextFrameIndex(framesDir());
    if (m_startIndex->value() < next) {
        const auto answer = QMessageBox::question(this, tr("Overwrite frames?"),
            tr("Frames already exist from #%1 on. Replace them?").arg(m_startIndex->value()));
        if (answer != QMessageBox::Yes) return;
    }

    pushMotorSettings();

    ScanManager::Config config;
    config.framesDir = framesDir();
    config.startIndex = m_startIndex->value();
    config.totalFrames = m_totalFrames->value();
    config.settleMs = m_settleMs->value();
    config.continuous = m_scanMode->currentData().toBool();
    config.waitForCamera = m_waitForCamera->isChecked();
    config.trigger = ScanManager::Trigger(m_trigger->currentData().toInt());
    if (config.continuous && config.trigger == ScanManager::Trigger::LiveView) {
        config.waitForCamera = false;
        if (qobject_cast<SimulatedCamera*>(m_camera.data()))
            log(tr("⚠ The simulated camera's live view never stands still: film jump detection cannot work with it."));
    }
    if (config.continuous && config.waitForCamera) {
        // To be able to stop at the hold point, the motor brakes v²/2a steps ahead of it:
        // more than about half the hold distance and it slows down at every frame
        const double v = m_speed->value(), a = m_accel->value();
        const double brake = v * v / (2 * a);
        const double hold = m_frameSteps->value() * m_holdPercent->value() / 100.0;
        if (brake > hold / 2)
            log(tr("⚠ Continuous mode: at %1 steps/s the motor needs %2 steps to stop, too many for a "
                   "hold point at %3 steps: it will slow down at every frame. Raise Acceleration to at "
                   "least %4 steps/s² (Motor tab).")
                    .arg(v).arg(int(brake)).arg(int(hold)).arg(int(v * v / hold) + 1));
    }

    QString error;
    if (!m_scan->start(config, &error)) {
        QMessageBox::warning(this, tr("Scan"), error);
        return;
    }
    saveSettings();
    updateControls();
}

void MainWindow::onScanStateChanged(ScanManager::State state) {
    const bool running = state != ScanManager::State::Idle;
    if (running != m_keepAwake.isActive()) {
        m_keepAwake.setActive(running);
        log(running ? tr("The Mac and its display are kept awake until the scan ends")
                    : tr("The Mac may sleep again"));
    }
    updateControls();
}

void MainWindow::onFrameCaptured(int index, const QString& file) {
    if (!showImageFile(file, tr("Frame #%1").arg(index))) {
        // RAW only: Qt cannot decode ARW, show the live view instead
        const QImage live = m_camera ? m_camera->grabLiveView() : QImage();
        m_preview->setImage(live, tr("Frame #%1 (live view preview)").arg(index));
    }
    const double spf = m_scan->secondsPerFrame();
    QString info = tr("%1 frame(s) — %2 s/frame").arg(m_scan->capturedCount()).arg(spf, 0, 'f', 2);
    if (m_scan->totalFrames() > 0 && spf > 0) {
        const int remaining = int((m_scan->totalFrames() - m_scan->capturedCount()) * spf);
        info += tr(" — %1 left").arg(QTime(0, 0).addSecs(remaining).toString("hh:mm:ss"));
    }
    const double cam = m_scan->cameraSecondsPerFrame();
    if (m_scanMode->currentData().toBool() && cam > 0)
        info += tr("\nCamera: %1 s per frame → no skipped frame up to about %2 steps/s")
                    .arg(cam, 0, 'f', 2).arg(int(m_frameSteps->value() / cam));
    if (m_scan->skippedFrames() > 0)
        info += tr("\n⚠ %n film frame(s) skipped", "", m_scan->skippedFrames());
    if (m_scan->fallbackShots() > 0)
        info += tr("\n⚠ %n shot(s) without a detected film jump", "", m_scan->fallbackShots());
    m_scanInfo->setText(info);
}

void MainWindow::onScanFinished(int captured) {
    m_scanProgress->setRange(0, 100);
    m_scanProgress->setValue(captured > 0 ? 100 : 0);
    updateControls();
    updateStartIndex();
    if (captured > 0 && m_autoEncode->isChecked()) startEncoding();
}

void MainWindow::startEncoding() {
    VideoEncoder::Options options;
    options.framesDir = framesDir();
    options.outputFile = QDir(projectDir()).filePath(QFileInfo(projectDir()).fileName());
    options.fps = m_fps->currentData().toDouble();
    options.source = VideoEncoder::Source(m_source->currentData().toInt());
    options.presetId = m_format->currentData().toString();
    options.flip = Qt::Orientations::fromInt(m_orientation->currentData().toInt());
    for (const LutEntry& entry : m_luts)
        if (entry.applied) options.lutFiles << entry.file;

    m_player->close();   // the encode may overwrite the video being shown
    QString error;
    if (!m_encoder->start(options, &error)) {
        updateVideo();
        log(tr("Cannot encode: %1").arg(error));
        return;
    }
    log(tr("Encoding: %1").arg(m_format->currentText()));
    updateControls();
}

void MainWindow::onEncodingFinished(bool success, const QString& result) {
    log(success ? tr("Video written: %1").arg(result) : tr("Encode failed: %1").arg(result));
    if (success) {   // select the new video (shown if “Show video” is ticked)
        refreshVideos();
        m_videoCombo->setCurrentIndex(qMax(0, m_videoCombo->findData(QFileInfo(result).absoluteFilePath())));
    }
    updateControls();
    updateStartIndex();
}

// ---------------------------------------------------------------------------

QWidget* MainWindow::buildLutList() {
    auto* rows = new QWidget;
    m_lutRows = new QVBoxLayout(rows);
    m_lutRows->setContentsMargins(4, 4, 18, 4);   // room for the overlay scroll bar
    m_lutRows->setAlignment(Qt::AlignTop);
    auto* scroll = new QScrollArea;
    scroll->setWidget(rows);
    scroll->setWidgetResizable(true);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scroll->setMinimumHeight(130);
    scroll->setMaximumHeight(190);

    auto* add = new QPushButton(tr("Add LUTs…"));
    add->setToolTip(tr("One or several .cube, .ilut or .olut files. Click Apply to use a LUT for the preview, "
                       "the video player and the next export. The captured files are never modified.\n"
                       "Each LUT expects a given kind of picture: normal (Rec.709 / sRGB), log (S-Log3...) or "
                       "film negative. Two LUTs that invert the picture cancel each other's inversion."));
    connect(add, &QPushButton::clicked, this, [this] {
        const QString dir = m_luts.isEmpty() ? QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation)
                                             : QFileInfo(m_luts.last().file).absolutePath();
        const QStringList files = QFileDialog::getOpenFileNames(this, tr("Add LUTs"), dir,
            tr("LUTs (*.cube *.ilut *.olut *.CUBE *.ILUT *.OLUT)"));
        QStringList errors;
        for (const QString& file : files) {
            QString error;
            if (!addLut(file, &error)) errors << tr("%1: %2").arg(QFileInfo(file).fileName(), error);
        }
        rebuildLutRows();
        if (!errors.isEmpty()) QMessageBox::warning(this, tr("LUTs"), errors.join('\n'));
    });
    auto* detect = new QPushButton(tr("Detect"));
    detect->setToolTip(tr("LUTs are added automatically (but not applied) from the scan folder or, if another video "
                          "is selected, from the folder of that video (and from a “LUTs” folder inside).\n"
                          "This button searches again, including the LUTs removed from the list."));
    connect(detect, &QPushButton::clicked, this, [this] { detectLuts(true); });
    // Files may have been added in the Finder meanwhile
    connect(qApp, &QGuiApplication::applicationStateChanged, this, [this](Qt::ApplicationState state) {
        if (state == Qt::ApplicationActive) detectLuts();
    });

    auto* buttons = new QHBoxLayout;
    buttons->addWidget(add);
    buttons->addWidget(detect);
    auto* box = new QWidget;
    auto* layout = new QVBoxLayout(box);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->addWidget(scroll);
    layout->addLayout(buttons);
    return box;
}

void MainWindow::loadLut(LutEntry& entry) {
    entry.hash.clear();
    entry.error.clear();
    if (!entry.lut.load(entry.file, &entry.error)) return;
    QFile file(entry.file);
    QCryptographicHash hash(QCryptographicHash::Sha1);
    if (file.open(QIODevice::ReadOnly) && hash.addData(&file)) entry.hash = hash.result().toHex();
}

// The caller then calls rebuildLutRows()
bool MainWindow::addLut(const QString& file, QString* error, bool detected) {
    LutEntry entry;
    entry.detected = detected;
    entry.file = QFileInfo(file).absoluteFilePath();
    loadLut(entry);
    if (entry.lut.isNull()) { *error = entry.error; return false; }

    for (LutEntry& e : m_luts) {
        if (e.file == entry.file || e.hash == entry.hash) {
            e.detected = e.detected && detected;   // chosen by the user: kept in the list
            if (e.hash == entry.hash && !e.lut.isNull()) { *error = tr("already in the list"); return false; }
            // Edited since, or missing and found again (maybe elsewhere)
            entry.applied = e.applied;
            entry.detected = e.detected;
            e = entry;
            return true;
        }
    }
    m_ignoredLuts.removeAll(QString::fromLatin1(entry.hash));

    // Usual order by default: input LUTs, .cube, output LUTs
    auto rank = [](const QString& name) {
        return name.endsWith(".ilut", Qt::CaseInsensitive) ? 0 : name.endsWith(".olut", Qt::CaseInsensitive) ? 2 : 1;
    };
    int index = 0;
    for (int i = 0; i < int(m_luts.size()); ++i)
        if (rank(m_luts[i].file) <= rank(entry.file)) index = i + 1;
    m_luts.insert(index, entry);
    return true;
}

void MainWindow::removeLut(int index) {
    const QString hash = QString::fromLatin1(m_luts[index].hash);
    if (!hash.isEmpty() && !m_ignoredLuts.contains(hash)) m_ignoredLuts << hash;
    m_luts.removeAt(index);
    rebuildLutRows();
}

// Where LUTs are detected: the folder of the other video if it is selected, else the scan folder
QStringList MainWindow::lutFolders() const {
    const bool other = !m_otherVideo.isEmpty() && m_videoCombo->currentData().toString() == m_otherVideo;
    const QDir dir(other ? QFileInfo(m_otherVideo).absolutePath() : projectDir());
    QStringList folders { dir.absolutePath(), QDir(dir.filePath("LUTs")).absolutePath() };
    if (!other) {
        folders << QDir(framesDir()).absolutePath();
        // The folder chosen in the Scan tab, even if the film has no folder in it yet
        const QString root = m_rootDir->text().trimmed();
        if (!root.isEmpty()) folders << QDir(root).absolutePath() << QDir(QDir(root).filePath("LUTs")).absolutePath();
    }
    return folders;
}

// Adds the LUTs found in lutFolders(), not applied: several LUTs rarely go together.
// Those found in other folders earlier are dropped, unless they are applied
void MainWindow::detectLuts(bool includeRemoved) {
    if (m_scan->isRunning()) return;
    constexpr int kMaxLuts = 30;
    constexpr qint64 kMaxBytes = 64 * 1024 * 1024;

    if (includeRemoved) {
        m_ignoredLuts.clear();
        m_checkedLuts.clear();
    }
    const QStringList dirs = lutFolders();
    if (dirs != m_lutFolders) {   // a LUT is only ignored until another folder is selected
        m_lutFolders = dirs;
        m_ignoredLuts.clear();
        m_checkedLuts.clear();
    }
    const auto dropped = m_luts.removeIf([&](const LutEntry& e) {
        return e.detected && !e.applied && !dirs.contains(QFileInfo(e.file).absolutePath());
    });
    if (dropped > 0) m_checkedLuts.clear();   // found again when coming back to their folder

    int added = 0;
    bool changed = dropped > 0, full = false;
    for (const QString& dir : dirs) {
        const QFileInfoList files = QDir(dir).entryInfoList({ "*.cube", "*.ilut", "*.olut" }, QDir::Files, QDir::Name);
        for (const QFileInfo& info : files) {
            const QString file = info.absoluteFilePath();
            const QString key = QString("%1|%2|%3").arg(file).arg(info.size()).arg(info.lastModified().toMSecsSinceEpoch());
            if (m_checkedLuts.contains(key) || info.size() > kMaxBytes) continue;
            const bool listed = std::any_of(m_luts.cbegin(), m_luts.cend(),
                                            [&](const LutEntry& e) { return e.file == file; });
            if (!listed && m_luts.size() >= kMaxLuts) { full = true; continue; }
            m_checkedLuts.insert(key);

            LutEntry found;
            found.file = file;
            loadLut(found);
            if (found.lut.isNull()) {
                log(tr("LUT not added: %1 (%2)").arg(file, found.error));
                continue;
            }
            if (!listed && m_ignoredLuts.contains(QString::fromLatin1(found.hash))) continue;
            const auto before = m_luts.size();
            QString error;
            if (!addLut(file, &error, true)) continue;   // a copy of one already in the list
            changed = true;
            if (m_luts.size() > before) {
                ++added;
                log(tr("LUT found: %1 (click Apply in the Export tab to use it)").arg(file));
            }
        }
    }
    if (changed) rebuildLutRows();
    if (includeRemoved) {
        log(added ? tr("%1 LUT(s) added").arg(added) : tr("No new LUT found"));
        if (full) log(tr("⚠ The list is limited to %1 LUTs for automatic detection: some were not added.").arg(kMaxLuts));
    }
}

void MainWindow::rebuildLutRows() {
    while (QLayoutItem* item = m_lutRows->takeAt(0)) {
        if (QWidget* row = item->widget()) {
            row->hide();
            row->deleteLater();   // may hold the button being clicked
        }
        delete item;
    }
    if (m_luts.isEmpty()) m_lutRows->addWidget(hint(tr("No LUT. Add some, or put them in the folder of the scan or of the selected video.")));

    for (int i = 0; i < int(m_luts.size()); ++i) {
        const LutEntry& entry = m_luts[i];
        const QString name = QFileInfo(entry.file).fileName();
        auto* label = new QLabel(entry.lut.isNull() ? tr("⚠ %1").arg(name) : name);
        label->setTextFormat(Qt::PlainText);
        label->setWordWrap(true);
        label->setToolTip(entry.lut.isNull() ? tr("%1\n%2").arg(entry.file, entry.error) : entry.file);

        auto* apply = new QPushButton(entry.applied ? tr("✓ Applied") : tr("Apply"));
        apply->setCheckable(true);
        apply->setChecked(entry.applied);
        connect(apply, &QPushButton::toggled, this, [this, i, apply](bool on) {
            m_luts[i].applied = on;
            apply->setText(on ? tr("✓ Applied") : tr("Apply"));
            updateLuts();
        });
        auto tool = [this](const QString& text, const QString& tip, bool enabled, auto&& slot) {
            auto* b = new QToolButton;
            b->setText(text);
            b->setToolTip(tip);
            b->setEnabled(enabled);
            connect(b, &QToolButton::clicked, this, slot);
            return b;
        };
        auto* row = new QWidget;
        auto* layout = new QHBoxLayout(row);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->addWidget(label, 1);
        layout->addWidget(apply);
        layout->addWidget(tool("▲", tr("Apply earlier"), i > 0, [this, i] {
            m_luts.swapItemsAt(i, i - 1);
            rebuildLutRows();
        }));
        layout->addWidget(tool("▼", tr("Apply later"), i + 1 < int(m_luts.size()), [this, i] {
            m_luts.swapItemsAt(i, i + 1);
            rebuildLutRows();
        }));
        layout->addWidget(tool("✕", tr("Remove from the list (the file is kept)"), true, [this, i] { removeLut(i); }));
        m_lutRows->addWidget(row);
    }
    updateLuts();
}

// An applied but unreadable LUT is left out here, but makes the encode fail: no video
// is silently produced without it
void MainWindow::updateLuts() {
    QVector<ColorLut> active;
    for (const LutEntry& entry : m_luts)
        if (entry.applied && !entry.lut.isNull()) active << entry.lut;
    m_preview->setLuts(active);
    m_player->setLuts(active);
}

void MainWindow::openOtherVideo(const QString& file) {
    m_otherVideo = file.isEmpty() ? QString() : QFileInfo(file).absoluteFilePath();
    refreshVideos();
    if (!m_otherVideo.isEmpty()) {
        m_videoCombo->setCurrentIndex(qMax(0, m_videoCombo->findData(m_otherVideo)));
        m_showVideo->setChecked(true);
    }
    detectLuts();   // refreshVideos() changes the selection without a signal
}

bool MainWindow::showImageFile(const QString& file, const QString& caption) {
    QImageReader reader(file);
    reader.setAutoTransform(true);
    // Full-size stills are ~33 MP: decode a smaller version for the preview
    const QSize full = reader.size();
    if (full.isValid() && full.width() > 2000) reader.setScaledSize(full.scaled(2000, 2000, Qt::KeepAspectRatio));
    const QImage image = reader.read();
    if (image.isNull()) {
        m_preview->setImage({}, {});
        if (!m_scan->isRunning()) log(tr("No preview for %1 (%2)").arg(file, reader.errorString()));
        return false;
    }
    m_preview->setImage(image, caption);
    return true;
}

// Lists the videos of the film folder, most recent first, then the one chosen elsewhere
void MainWindow::refreshVideos() {
    const QFileInfoList files = QDir(projectDir()).entryInfoList({ "*.mov", "*.mp4", "*.mkv" },
                                                                 QDir::Files, QDir::Time);
    const QString current = m_videoCombo->currentData().toString();
    if (!m_otherVideo.isEmpty() && !QFileInfo(m_otherVideo).isFile()) {
        log(tr("Video not found: %1").arg(m_otherVideo));
        m_otherVideo.clear();
    }
    m_otherVideoLabel->setText(m_otherVideo.isEmpty() ? tr("None") : QFileInfo(m_otherVideo).fileName());
    m_otherVideoLabel->setToolTip(m_otherVideo);
    {
        const QSignalBlocker blocker(m_videoCombo);
        m_videoCombo->clear();
        for (const QFileInfo& f : files) m_videoCombo->addItem(f.fileName(), f.absoluteFilePath());
        if (!m_otherVideo.isEmpty() && m_videoCombo->findData(m_otherVideo) < 0)
            m_videoCombo->addItem(tr("%1 (chosen file)").arg(QFileInfo(m_otherVideo).fileName()), m_otherVideo);
        m_videoCombo->setCurrentIndex(m_videoCombo->count() == 0 ? -1 : qMax(0, m_videoCombo->findData(current)));
    }
    updateVideo();
}

// Shows the player (Export tab only) or the preview. The file is released whenever the player is hidden:
// reading it would slow down a scan, and an encode may overwrite it
void MainWindow::updateVideo() {
    const QString file = m_videoCombo->currentData().toString();
    const bool idle = !m_scan->isRunning() && !m_encoder->isRunning();
    const bool available = !file.isEmpty() && idle;
    m_otherVideoChoose->setEnabled(idle);
    m_otherVideoClear->setEnabled(idle && !m_otherVideo.isEmpty());
    const bool exportTab = m_tabs && m_tabs->currentWidget() == m_exportPage;
    m_videoBar->setVisible(exportTab && !file.isEmpty());
    m_videoBar->setEnabled(available);

    if (exportTab && available && m_showVideo->isChecked()) {
        m_viewStack->setCurrentWidget(m_player);
        if (m_player->file() != file) m_player->open(file, VideoEncoder::embeddedLuts(file));
    } else {
        if (!m_player->file().isEmpty()) m_player->close();
        m_viewStack->setCurrentWidget(m_preview);
    }
}

void MainWindow::updateControls() {
    updateVideo();
    const bool portOpen = m_arduino->isOpen();
    const bool arduinoReady = m_arduino->isReady();
    const bool camOpen = m_camera && m_camera->isOpen();
    const bool scanning = m_scan->isRunning();
    const bool paused = m_scan->state() == ScanManager::State::Paused;
    const bool encoding = m_encoder->isRunning();

    m_portCombo->setEnabled(!portOpen);
    m_portRefresh->setEnabled(!portOpen);
    m_arduinoButton->setText(portOpen ? tr("Disconnect Arduino") : tr("Connect Arduino"));
    m_arduinoButton->setEnabled(!scanning);

    m_cameraCombo->setEnabled(!camOpen);
    m_cameraRefresh->setEnabled(!camOpen);
    m_cameraButton->setText(camOpen ? tr("Disconnect camera") : tr("Connect camera"));
    m_cameraButton->setEnabled(!scanning && m_cameraCombo->count() > 0);

    m_motorBox->setEnabled(arduinoReady && (!scanning || paused));
    m_cameraBox->setEnabled(camOpen && (!scanning || paused));
    m_scanSettingsBox->setEnabled(!scanning);

    m_startButton->setEnabled(!scanning && !encoding && arduinoReady && camOpen);
    m_pauseButton->setEnabled(scanning);
    m_pauseButton->setText(paused ? tr("Resume") : tr("Pause"));
    m_stopButton->setEnabled(scanning);
    m_encodeButton->setEnabled(!scanning);
    m_encodeButton->setText(encoding ? tr("Cancel encode") : tr("Encode video"));

    m_statusArduino->setText(arduinoReady ? tr("● Arduino ready") : portOpen ? tr("◐ Arduino (booting…)") : tr("○ Arduino"));
    m_statusCamera->setText(camOpen ? tr("● %1").arg(m_camera->displayName()) : tr("○ Camera"));
}

void MainWindow::log(const QString& message) {
    if (message.isEmpty()) return;
    m_log->appendPlainText(QString("[%1] %2").arg(QTime::currentTime().toString("HH:mm:ss"), message));
}

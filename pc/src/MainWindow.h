#pragma once

#include "Camera.h"
#include "ColorLut.h"
#include "KeepAwake.h"
#include "ScanManager.h"

#include <QHash>
#include <QList>
#include <QMainWindow>
#include <QPointer>
#include <QSet>
#include <QTimer>
#include <QVector>

class ArduinoController;
class PreviewWidget;
class VideoEncoder;
class VideoPlayer;

class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QProgressBar;
class QPushButton;
class QSpinBox;
class QStackedWidget;
class QTabWidget;
class QVBoxLayout;
class QWidget;

class MainWindow : public QMainWindow {
    Q_OBJECT

public:
    explicit MainWindow(QWidget* parent = nullptr);
    ~MainWindow() override;

protected:
    void closeEvent(QCloseEvent* event) override;

private:
    struct LutEntry;

    // UI construction
    QWidget* buildConnectionTab();
    QWidget* buildMotorTab();
    QWidget* buildCameraTab();
    QWidget* buildScanTab();
    QWidget* buildExportTab();
    void loadSettings();
    void saveSettings();

    // Arduino
    void refreshPorts();
    void toggleArduino();
    void onArduinoReady(bool ready);
    void pushMotorSettings();

    // Camera
    void refreshCameras(bool thorough = false);
    void toggleCamera();
    void onCameraConnected(bool connected);
    void refreshCameraSettings();
    void applyCameraSetting(Camera::Setting s);
    void takeTestShot();
    void onCameraCaptured(const QStringList& files);
    void pollLiveView();

    // Scan & export
    QString projectDir() const;
    QString framesDir() const;
    void onFilmChanged();
    void updateStartIndex();
    void startScan();
    void onScanStateChanged(ScanManager::State state);
    void onFrameCaptured(int index, const QString& file);
    void onScanFinished(int captured);
    void startEncoding();
    void onEncodingFinished(bool success, const QString& result);

    QWidget* buildLutList();
    static void loadLut(LutEntry& entry);
    bool addLut(const QString& file, QString* error, bool detected = false);
    QStringList lutFolders() const;
    void removeLut(int index);
    void detectLuts(bool includeRemoved = false);
    void rebuildLutRows();
    void updateLuts();
    void openOtherVideo(const QString& file);   // empty = none
    bool showImageFile(const QString& file, const QString& caption);
    void refreshVideos();
    void updateVideo();
    void updateControls();
    void log(const QString& message);

    ArduinoController* m_arduino;
    ScanManager*       m_scan;
    VideoEncoder*      m_encoder;
    KeepAwake          m_keepAwake;      // during a scan, pauses included
    QList<Camera*>     m_cameras;        // simulated + discovered Sony cameras
    QPointer<Camera>   m_camera;         // the connected one
    QTimer             m_liveViewTimer;
    QTimer             m_filmEditTimer;   // while the folder or the film name is being typed
    bool               m_testShotPending = false;

    PreviewWidget*  m_preview;
    VideoPlayer*    m_player;
    QStackedWidget* m_viewStack;       // preview or video player
    QTabWidget*     m_tabs = nullptr;
    QWidget*        m_exportPage = nullptr;
    QWidget*        m_videoBar;        // only visible in the Export tab, if there is a video
    QCheckBox*      m_showVideo;
    QComboBox*      m_videoCombo;
    QPlainTextEdit* m_log;
    QLabel*         m_statusArduino;
    QLabel*         m_statusCamera;
    QLabel*         m_statusPosition;

    // Connection tab
    QComboBox*   m_portCombo;
    QPushButton* m_portRefresh;
    QPushButton* m_arduinoButton;
    QComboBox*   m_cameraCombo;
    QPushButton* m_cameraRefresh;
    QPushButton* m_cameraButton;

    // Motor tab
    QWidget*        m_motorBox;
    QSpinBox*       m_frameSteps;
    QDoubleSpinBox* m_speed;
    QDoubleSpinBox* m_accel;
    QSpinBox*       m_jogSteps;
    QCheckBox*      m_driverEnabled;

    // Camera tab
    QWidget*   m_cameraBox;
    QCheckBox* m_liveView;
    QHash<Camera::Setting, QComboBox*> m_settingCombos;
    QLabel*    m_captureSummary;

    // Scan tab
    QLineEdit*   m_rootDir;
    QLineEdit*   m_filmName;
    QSpinBox*    m_totalFrames;
    QSpinBox*    m_startIndex;
    QSpinBox*    m_settleMs;
    QComboBox*   m_scanMode;
    QSpinBox*    m_holdPercent;
    QCheckBox*   m_waitForCamera;
    QComboBox*   m_trigger;
    QPushButton* m_startButton;
    QPushButton* m_pauseButton;
    QPushButton* m_stopButton;
    QProgressBar* m_scanProgress;
    QLabel*      m_scanInfo;
    QLabel*      m_framesInfo;
    QComboBox*   m_fps;
    QComboBox*   m_source;
    QComboBox*   m_format;
    QComboBox*   m_orientation;
    // LUTs in the order they are applied
    struct LutEntry {
        QString    file;
        QByteArray hash;              // of the content, to recognise copies
        ColorLut   lut;               // null if the file cannot be read
        QString    error;
        bool       applied = false;   // used for the preview, the player and the export
        bool       detected = false;  // added by detectLuts(), not chosen by the user
    };
    QVector<LutEntry> m_luts;
    QStringList       m_lutFolders;    // searched last by detectLuts()
    QStringList       m_ignoredLuts;   // hashes of the LUTs removed since: not added again automatically
    QSet<QString>     m_checkedLuts;   // files already examined by detectLuts()
    QVBoxLayout*      m_lutRows;
    QLabel*           m_otherVideoLabel;
    QPushButton*      m_otherVideoChoose;
    QPushButton*      m_otherVideoClear;
    QString           m_otherVideo;    // chosen outside of the film folder
    QCheckBox*   m_autoEncode;
    QPushButton* m_encodeButton;
    QProgressBar* m_encodeProgress;
    QWidget*     m_scanSettingsBox;
};

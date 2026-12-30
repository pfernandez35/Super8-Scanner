#pragma once

#include <QList>
#include <QObject>
#include <QProcess>
#include <QString>
#include <QStringList>
#include <QTemporaryDir>

#include <memory>

// Assembles frame_000001.<ext>, frame_000002.<ext>... into a video with FFmpeg.
// JPEG and TIFF frames are read directly.
// RAW (ARW) and HEIF frames are first developed into 16-bit TIFF files (frames_tiff/):
// ARW with LibRaw's dcraw_emu (macOS sips as an 8-bit fallback), HEIF with FFmpeg.
class VideoEncoder : public QObject {
    Q_OBJECT

public:
    enum class Source { Auto, Raw, Tiff, Heif, Jpeg };
    Q_ENUM(Source)

    struct Preset {
        QString     id;           // stable key, saved in the settings
        QString     label;
        QString     extension;
        QStringList codecArgs;    // FFmpeg output options
        QString     pixelFormat;
        bool        yuv = true;   // false for RGB output (no matrix conversion)
        bool        evenSize = false;   // chroma subsampling needs even dimensions
    };

    struct Options {
        QString framesDir;
        QString outputFile;     // without extension, added from the preset
        double  fps = 18.0;
        Source  source = Source::Auto;
        QString presetId;
        Qt::Orientations flip;  // applied to the video only (both = 180° rotation)
        QStringList lutFiles;   // LUTs applied to the video only, in this order
    };

    explicit VideoEncoder(QObject* parent = nullptr);
    ~VideoEncoder() override;

    static const QList<Preset>& presets();
    static const Preset* preset(const QString& id);
    static QString ffmpegPath();
    static QString embeddedLuts(const QString& videoFile);   // names of the LUTs it was exported with
    static QString developerDescription(Source source);   // empty if no tool found
    static QString sourceLabel(Source source);
    static QStringList extensionsFor(Source source);

    bool start(const Options& options, QString* error);
    void cancel();
    bool isRunning() const;

signals:
    void progress(int percent);
    void finished(bool success, const QString& outputFileOrError);
    void logMessage(const QString& line);

private:
    struct Job { QString input; QString output; bool useSips = false; };

    void developNext();
    void onDeveloped(QProcess* process, const Job& job, int exitCode);
    void startFfmpeg();
    void onFfmpegStdout();
    void onFfmpegFinished(int exitCode, QProcess::ExitStatus status);
    void fail(const QString& error);

    Options       m_options;
    const Preset* m_preset = nullptr;
    QString       m_inputDir;         // folder FFmpeg reads from
    QString       m_inputExt;
    int           m_firstIndex = 1;
    int           m_frameCount = 0;

    QList<Job>        m_jobs;          // frames waiting to be developed
    QList<QProcess*>  m_developers;    // running dcraw_emu / sips processes
    int               m_developed = 0;
    int               m_toDevelop = 0;

    QProcess m_ffmpeg;
    std::unique_ptr<QTemporaryDir> m_lutDir;   // copies of the LUTs read by FFmpeg
    QString  m_lutFilter;                      // empty = no LUT
    QString  m_lutNames;                       // saved in the video
    QString  m_output;
    QString  m_lastError;
    bool     m_running = false;
    bool     m_cancelled = false;
};

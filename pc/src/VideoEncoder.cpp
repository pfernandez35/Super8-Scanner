#include "VideoEncoder.h"

#include "ColorLut.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>
#include <QSet>

#include <algorithm>
#include <QStandardPaths>
#include <QThread>

namespace {

QString findTool(const QString& name) {
    // Apps started from the Finder do not get Homebrew in their PATH
    QString path = QStandardPaths::findExecutable(name, { "/opt/homebrew/bin", "/usr/local/bin" });
    if (path.isEmpty()) path = QStandardPaths::findExecutable(name);
    return path;
}

QString developedName(int index) {
    return QString("frame_%1.tif").arg(index, 6, 10, QChar('0'));
}

// Start of the comment tag of the videos exported with LUTs
const QString kLutTag = QStringLiteral("Super8Scanner LUTs: ");

} // namespace

VideoEncoder::VideoEncoder(QObject* parent)
    : QObject(parent)
{
    connect(&m_ffmpeg, &QProcess::readyReadStandardOutput, this, &VideoEncoder::onFfmpegStdout);
    connect(&m_ffmpeg, &QProcess::readyReadStandardError, this, [this] {
        const auto lines = QString::fromUtf8(m_ffmpeg.readAllStandardError()).split('\n', Qt::SkipEmptyParts);
        for (const QString& line : lines) {
            m_lastError = line.trimmed();
            emit logMessage("ffmpeg: " + m_lastError);
        }
    });
    connect(&m_ffmpeg, &QProcess::finished, this, &VideoEncoder::onFfmpegFinished);
}

VideoEncoder::~VideoEncoder() {
    cancel();
}

// ---------------------------------------------------------------------------
// Output formats
// ---------------------------------------------------------------------------

const QList<VideoEncoder::Preset>& VideoEncoder::presets() {
    // Labels: codec — profile, chroma subsampling, bit depth (container)
    static const QList<Preset> list = {
        { "h264_420", "H.264 — High, 4:2:0 8-bit (MP4)", "mp4",
          { "-c:v", "libx264", "-preset", "slow", "-crf", "16", "-movflags", "+faststart" },
          "yuv420p", true, true },
        { "h264_444_lossless", "H.264 — High 4:4:4 Predictive, 4:4:4 8-bit, lossless (MP4)", "mp4",
          { "-c:v", "libx264", "-preset", "slow", "-qp", "0" },
          "yuv444p", true, false },
        { "hevc_420_10", "HEVC (H.265) — Main 10, 4:2:0 10-bit (MP4)", "mp4",
          { "-c:v", "libx265", "-preset", "slow", "-crf", "14", "-tag:v", "hvc1", "-movflags", "+faststart" },
          "yuv420p10le", true, true },
        { "hevc_422_10", "HEVC (H.265) — Main 4:2:2 10, 4:2:2 10-bit (MOV)", "mov",
          { "-c:v", "libx265", "-preset", "slow", "-crf", "14", "-tag:v", "hvc1" },
          "yuv422p10le", true, true },
        { "hevc_444_10", "HEVC (H.265) — Main 4:4:4 10, 4:4:4 10-bit (MOV)", "mov",
          { "-c:v", "libx265", "-preset", "slow", "-crf", "14", "-tag:v", "hvc1" },
          "yuv444p10le", true, false },
        { "hevc_444_lossless", "HEVC (H.265) — Main 4:4:4 10, 4:4:4 10-bit, lossless (MKV)", "mkv",
          { "-c:v", "libx265", "-preset", "slow", "-x265-params", "lossless=1" },
          "yuv444p10le", true, false },
        { "prores_422hq", "Apple ProRes 422 HQ — 4:2:2 10-bit (MOV)", "mov",
          { "-c:v", "prores_ks", "-profile:v", "3", "-vendor", "apl0" },
          "yuv422p10le", true, true },
        { "prores_4444", "Apple ProRes 4444 — 4:4:4 10-bit (MOV)", "mov",
          { "-c:v", "prores_ks", "-profile:v", "4", "-vendor", "apl0" },
          "yuv444p10le", true, false },
        { "prores_4444xq", "Apple ProRes 4444 XQ — 4:4:4 10-bit (MOV)", "mov",
          { "-c:v", "prores_ks", "-profile:v", "5", "-vendor", "apl0" },
          "yuv444p10le", true, false },
        { "dnxhr_444", "Avid DNxHR 444 — 4:4:4 10-bit (MOV)", "mov",
          { "-c:v", "dnxhd", "-profile:v", "dnxhr_444" },
          "yuv444p10le", true, false },
        { "ffv1_444_10", "FFV1 v3 — YUV 4:4:4 10-bit, lossless (MKV)", "mkv",
          { "-c:v", "ffv1", "-level", "3", "-g", "1", "-slices", "16", "-slicecrc", "1" },
          "yuv444p10le", true, false },
        { "ffv1_rgb16", "FFV1 v3 — RGB 16-bit, lossless (MKV)", "mkv",
          { "-c:v", "ffv1", "-level", "3", "-g", "1", "-slices", "16", "-slicecrc", "1" },
          "gbrp16le", false, false },
    };
    return list;
}

const VideoEncoder::Preset* VideoEncoder::preset(const QString& id) {
    for (const Preset& p : presets())
        if (p.id == id) return &p;
    return nullptr;
}

// ---------------------------------------------------------------------------
// Frame sources
// ---------------------------------------------------------------------------

QString VideoEncoder::sourceLabel(Source source) {
    switch (source) {
        case Source::Auto: return tr("Auto (best files available: RAW > TIFF > HEIF > JPEG)");
        case Source::Raw:  return tr("RAW (.ARW) — developed to 16-bit TIFF");
        case Source::Tiff: return tr("TIFF (.TIF) — used as is");
        case Source::Heif: return tr("HEIF (.HIF) — converted to 16-bit TIFF");
        case Source::Jpeg: return tr("JPEG (.JPG) — 8-bit, used as is");
    }
    return {};
}

QStringList VideoEncoder::extensionsFor(Source source) {
    switch (source) {
        case Source::Jpeg: return { "jpg", "jpeg" };
        case Source::Raw:  return { "arw" };
        case Source::Tiff: return { "tif", "tiff" };
        case Source::Heif: return { "hif", "heif", "heic" };
        case Source::Auto: break;
    }
    return {};
}

QString VideoEncoder::ffmpegPath() {
    return findTool("ffmpeg");
}

QString VideoEncoder::embeddedLuts(const QString& videoFile) {
    const QString ffprobe = findTool("ffprobe");
    if (ffprobe.isEmpty()) return {};
    QProcess process;
    process.start(ffprobe, { "-v", "error", "-show_entries", "format_tags=comment",
                             "-of", "default=noprint_wrappers=1:nokey=1", videoFile });
    if (!process.waitForFinished(3000)) {
        process.kill();
        process.waitForFinished(1000);
        return {};
    }
    const QString comment = QString::fromUtf8(process.readAllStandardOutput()).trimmed();
    return comment.startsWith(kLutTag) ? comment.mid(kLutTag.size()) : QString();
}

QString VideoEncoder::developerDescription(Source source) {
    switch (source) {
        case Source::Auto:
        case Source::Tiff:
        case Source::Jpeg: return tr("none");
        case Source::Heif: return ffmpegPath().isEmpty() ? QString() : tr("FFmpeg (16-bit)");
        case Source::Raw:
            if (!findTool("dcraw_emu").isEmpty()) return tr("LibRaw dcraw_emu (16-bit)");
            return findTool("sips").isEmpty() ? QString() : tr("macOS sips (8-bit only)");
    }
    return {};
}

// ---------------------------------------------------------------------------

bool VideoEncoder::start(const Options& options, QString* error) {
    if (isRunning()) { *error = tr("An encode is already running"); return false; }
    if (ffmpegPath().isEmpty()) { *error = tr("FFmpeg not found (brew install ffmpeg)"); return false; }
    m_preset = preset(options.presetId);
    if (!m_preset) { *error = tr("Unknown video format: %1").arg(options.presetId); return false; }
    m_options = options;
    static const QRegularExpression re("^frame_(\\d{6})\\.(\\w+)$");
    const QStringList allFrames = QDir(options.framesDir).entryList({ "frame_*" }, QDir::Files, QDir::Name);

    if (m_options.source == Source::Auto) {
        // Best quality available among the captured files
        QSet<QString> present;
        for (const QString& f : allFrames) {
            const auto m = re.match(f);
            if (m.hasMatch()) present.insert(m.captured(2).toLower());
        }
        m_options.source = Source::Jpeg;
        for (Source s : { Source::Raw, Source::Tiff, Source::Heif }) {
            const QStringList exts = extensionsFor(s);
            if (std::any_of(exts.begin(), exts.end(), [&](const QString& e) { return present.contains(e); })) {
                m_options.source = s;
                break;
            }
        }
        emit logMessage(tr("Auto source: %1").arg(sourceLabel(m_options.source)));
    }

    // Collect the frames of the chosen source, in order
    const QStringList exts = extensionsFor(m_options.source);
    QList<QPair<int, QString>> frames;
    for (const QString& f : allFrames) {
        const auto m = re.match(f);
        if (m.hasMatch() && exts.contains(m.captured(2).toLower()))
            frames.append({ m.captured(1).toInt(), QDir(options.framesDir).filePath(f) });
    }
    if (frames.isEmpty()) {
        *error = tr("No %1 frames in %2").arg(exts.join('/'), options.framesDir);
        return false;
    }
    // FFmpeg's image2 demuxer stops at the first missing number
    for (int i = 1; i < frames.size(); ++i) {
        if (frames[i].first != frames[i - 1].first + 1) {
            *error = tr("Frame numbering stops after frame_%1: some frames are missing")
                         .arg(frames[i - 1].first, 6, 10, QChar('0'));
            return false;
        }
    }

    m_lutFilter.clear();
    m_lutNames.clear();
    m_lutDir.reset();
    if (!options.lutFiles.isEmpty()) {
        // FFmpeg reads .cube copies: their path needs no escaping in the filter (the original
        // may contain quotes, commas...), and they cannot change during the encode
        m_lutDir = std::make_unique<QTemporaryDir>();
        QString filter = "format=gbrp16le,";   // 16-bit RGB, whatever the source files
        for (int i = 0; i < options.lutFiles.size(); ++i) {
            const QString name = QFileInfo(options.lutFiles[i]).fileName();
            ColorLut lut;
            QString reason;
            if (!lut.load(options.lutFiles[i], &reason)) {
                *error = tr("LUT %1: %2").arg(name, reason);
                return false;
            }
            const QString copy = m_lutDir->filePath(QString("lut%1.cube").arg(i));
            if (!m_lutDir->isValid() || !lut.save(copy)) {
                *error = tr("Could not prepare the LUT for FFmpeg");
                return false;
            }
            filter += QString("%1=file=%2,").arg(lut.is3D() ? "lut3d" : "lut1d", copy);
            emit logMessage(tr("LUT %1: %2").arg(i + 1).arg(name));
        }
        m_lutFilter = filter;
        QStringList names;
        for (const QString& file : options.lutFiles) names << QFileInfo(file).fileName();
        m_lutNames = names.join(" + ");
    }

    m_firstIndex = frames.first().first;
    m_frameCount = int(frames.size());
    m_output = options.outputFile + "." + m_preset->extension;
    m_cancelled = false;
    m_lastError.clear();
    m_running = true;
    emit progress(0);

    if (m_options.source == Source::Jpeg || m_options.source == Source::Tiff) {
        m_inputDir = options.framesDir;
        m_inputExt = QFileInfo(frames.first().second).suffix();
        startFfmpeg();
        return true;
    }

    if (developerDescription(m_options.source).isEmpty()) {
        m_running = false;
        *error = tr("No tool available to read these files (brew install libraw)");
        return false;
    }

    // Develop into frames_tiff/, keeping TIFFs already developed by a previous run
    m_inputDir = QDir(QFileInfo(options.framesDir).absolutePath()).filePath("frames_tiff");
    m_inputExt = "tif";
    QDir().mkpath(m_inputDir);
    m_jobs.clear();
    for (const auto& [index, file] : frames) {
        const QString out = QDir(m_inputDir).filePath(developedName(index));
        const QFileInfo outInfo(out);
        if (outInfo.exists() && outInfo.lastModified() >= QFileInfo(file).lastModified()) continue;
        m_jobs.append({ file, out });
    }
    m_toDevelop = int(m_jobs.size());
    m_developed = 0;
    emit logMessage(tr("Developing %1 frame(s) with %2 (%3 already done)")
                        .arg(m_toDevelop).arg(developerDescription(m_options.source)).arg(m_frameCount - m_toDevelop));
    if (m_jobs.isEmpty()) {
        startFfmpeg();
        return true;
    }
    const int parallel = qMax(1, QThread::idealThreadCount() - 1);
    for (int i = 0; i < parallel && !m_jobs.isEmpty(); ++i) developNext();
    return true;
}

void VideoEncoder::developNext() {
    if (m_jobs.isEmpty() || m_cancelled) return;
    const Job job = m_jobs.takeFirst();

    auto* process = new QProcess(this);
    m_developers << process;
    connect(process, &QProcess::finished, this, [this, process, job](int exitCode) {
        onDeveloped(process, job, exitCode);
    });

    const QString dcraw = findTool("dcraw_emu");
    if (m_options.source == Source::Heif) {
        // FFmpeg rebuilds the tiled HEIF image and keeps its 10 bits in a 16-bit TIFF
        process->start(ffmpegPath(), { "-v", "error", "-y", "-i", job.input, "-frames:v", "1",
                                       "-pix_fmt", "rgb48le", job.output });
    } else if (!dcraw.isEmpty() && !job.useSips) {
        // 16-bit TIFF, camera white balance, sRGB primaries, AHD demosaicing.
        // dcraw_emu writes <input>.tiff next to the input; it is moved in onDeveloped().
        process->start(dcraw, { "-T", "-6", "-w", "-o", "1", "-q", "3", job.input });
    } else {
        process->start(findTool("sips"), { "-s", "format", "tiff", job.input, "--out", job.output });
    }
}

void VideoEncoder::onDeveloped(QProcess* process, const Job& job, int exitCode) {
    m_developers.removeOne(process);
    const QString output = QString::fromUtf8(process->readAllStandardError()).trimmed();
    process->deleteLater();
    if (m_cancelled) {
        if (m_developers.isEmpty()) fail(m_lastError.isEmpty() ? tr("Encode cancelled") : m_lastError);
        return;
    }

    if (m_options.source == Source::Raw && QFile::exists(job.input + ".tiff")) {
        QFile::remove(job.output);
        QFile::rename(job.input + ".tiff", job.output);
    }
    if (exitCode != 0 || !QFile::exists(job.output)) {
        // LibRaw may not know a recent body yet: retry this frame with macOS
        if (m_options.source == Source::Raw && !job.useSips && !findTool("dcraw_emu").isEmpty()
            && !findTool("sips").isEmpty()) {
            emit logMessage(tr("LibRaw could not read %1, falling back to macOS sips (8-bit)")
                                .arg(QFileInfo(job.input).fileName()));
            m_jobs.prepend({ job.input, job.output, true });
            developNext();
            return;
        }
        m_cancelled = true;
        m_jobs.clear();
        const auto running = m_developers;
        for (QProcess* p : running) p->kill();
        m_lastError = tr("Could not develop %1%2").arg(QFileInfo(job.input).fileName(),
                                                             output.isEmpty() ? QString() : ": " + output);
        if (m_developers.isEmpty()) fail(m_lastError);
        return;
    }

    ++m_developed;
    emit progress(m_developed * 50 / qMax(1, m_toDevelop));
    if (!m_jobs.isEmpty()) developNext();
    else if (m_developers.isEmpty()) startFfmpeg();
}

void VideoEncoder::startFfmpeg() {
    const Preset& p = *m_preset;
    QStringList args = {
        "-y", "-hide_banner", "-loglevel", "error", "-nostats", "-progress", "pipe:1",
        "-framerate", QString::number(m_options.fps),
        "-start_number", QString::number(m_firstIndex),
        "-i", QDir(m_inputDir).filePath("frame_%06d." + m_inputExt),
    };

    // Conversion to the output pixel format; YUV outputs are tagged BT.709 limited range
    // Flipped here rather than in frames_tiff/, so developed frames stay reusable
    QString filter;
    if (m_options.flip & Qt::Horizontal) filter += "hflip,";
    if (m_options.flip & Qt::Vertical)   filter += "vflip,";
    filter += m_lutFilter;
    filter += p.evenSize ? "scale=trunc(iw/2)*2:trunc(ih/2)*2" : "scale=iw:ih";
    if (p.yuv) filter += ":out_color_matrix=bt709:out_range=tv";
    filter += ",format=" + p.pixelFormat;
    args << "-vf" << filter << p.codecArgs << "-pix_fmt" << p.pixelFormat;
    if (p.yuv)
        args << "-colorspace" << "bt709" << "-color_primaries" << "bt709" << "-color_trc" << "bt709" << "-color_range" << "tv";
    if (!m_lutNames.isEmpty()) args << "-metadata" << "comment=" + kLutTag + m_lutNames;
    args << m_output;

    emit logMessage(QString("ffmpeg %1").arg(args.join(' ')));
    m_ffmpeg.start(ffmpegPath(), args);
}

void VideoEncoder::cancel() {
    if (!isRunning()) return;
    m_cancelled = true;
    m_jobs.clear();
    // waitForFinished() runs onDeveloped(), which edits m_developers
    const auto running = m_developers;
    for (QProcess* p : running) {
        p->kill();
        p->waitForFinished(2000);
    }
    if (m_ffmpeg.state() != QProcess::NotRunning) {
        m_ffmpeg.kill();
        m_ffmpeg.waitForFinished(3000);
    }
}

bool VideoEncoder::isRunning() const {
    return m_running;
}

void VideoEncoder::onFfmpegStdout() {
    // -progress output: key=value lines, "frame=<n>" gives the frames encoded so far
    const bool developed = m_options.source == Source::Raw || m_options.source == Source::Heif;
    while (m_ffmpeg.canReadLine()) {
        const QString line = QString::fromUtf8(m_ffmpeg.readLine()).trimmed();
        if (line.startsWith("frame=") && m_frameCount > 0) {
            const int pct = qMin(100, line.mid(6).toInt() * 100 / m_frameCount);
            emit progress(developed ? 50 + pct / 2 : pct);
        }
    }
}

void VideoEncoder::onFfmpegFinished(int exitCode, QProcess::ExitStatus status) {
    if (m_cancelled) {
        fail(tr("Encode cancelled"));
    } else if (status == QProcess::NormalExit && exitCode == 0) {
        m_running = false;
        emit progress(100);
        emit finished(true, m_output);
    } else {
        fail(m_lastError.isEmpty() ? tr("FFmpeg failed (code %1)").arg(exitCode) : m_lastError);
    }
}

void VideoEncoder::fail(const QString& error) {
    m_running = false;
    emit finished(false, error);
}

#include "SimulatedCamera.h"

#include <QDir>
#include <QImageWriter>
#include <QPainter>
#include <QPainterPath>
#include <QTimer>
#include <QtMath>

namespace {

// Same values and names as the Sony SDK / camera menus, so both cameras behave alike
enum FileFormat : quint64 { Jpeg = 1, Raw, RawJpeg, RawHeif, Heif };
enum JpegHeif : quint64 { SwitchJpeg = 1, SwitchHeif422, SwitchHeif420 };

const QList<Camera::Option> kFileFormats = {
    { "RAW", Raw }, { "RAW & JPEG", RawJpeg }, { "RAW & HEIF", RawHeif }, { "JPEG", Jpeg }, { "HEIF", Heif },
};
const QList<Camera::Option> kRawFileTypes = {
    { "Uncompressed", 0 }, { "Lossless Comp (L)", 5 }, { "Lossless Comp (M)", 4 },
    { "Lossless Comp (S)", 3 }, { "Compressed", 1 },
};
const QList<Camera::Option> kJpegHeif   = { { "JPEG", SwitchJpeg }, { "HEIF (4:2:2)", SwitchHeif422 }, { "HEIF (4:2:0)", SwitchHeif420 } };
const QList<Camera::Option> kQualities  = { { "Extra fine", 4 }, { "Fine", 3 }, { "Standard", 2 }, { "Light", 1 } };
const QList<Camera::Option> kSizes      = { { "L", 1 }, { "M", 2 }, { "S", 3 } };
const QList<Camera::Option> kIsoValues  = { { "ISO 100", 100 }, { "ISO 200", 200 }, { "ISO 400", 400 }, { "ISO 800", 800 } };
const QList<Camera::Option> kApertures  = { { "F4", 400 }, { "F5.6", 560 }, { "F8", 800 }, { "F11", 1100 } };

enum WhiteBalance : quint64 { WbAuto = 0x0000, WbDaylight = 0x0011, WbTungsten = 0x0014, WbColorTemp = 0x0100 };
const QList<Camera::Option> kWhiteBalances = {
    { "Auto", WbAuto }, { "Daylight", WbDaylight }, { "Incandescent", WbTungsten }, { "Color Temp./Filter", WbColorTemp },
};
const QList<Camera::Option> kColorTemps = [] {
    QList<Camera::Option> list;
    for (quint64 k = 2500; k <= 9900; k += 100) list << Camera::Option { QString("%1 K").arg(k), k };
    return list;
}();

const QList<Camera::Option>& optionsFor(Camera::Setting s) {
    switch (s) {
        case Camera::Setting::FileFormat:     return kFileFormats;
        case Camera::Setting::RawFileType:    return kRawFileTypes;
        case Camera::Setting::JpegHeifSwitch: return kJpegHeif;
        case Camera::Setting::ImageQuality:   return kQualities;
        case Camera::Setting::ImageSize:      return kSizes;
        case Camera::Setting::Iso:            return kIsoValues;
        case Camera::Setting::Aperture:       return kApertures;
        case Camera::Setting::WhiteBalance:   return kWhiteBalances;
        case Camera::Setting::ColorTemperature: return kColorTemps;
    }
    return kFileFormats;
}

} // namespace

SimulatedCamera::SimulatedCamera(QObject* parent)
    : Camera(parent)
{
    m_values[Setting::FileFormat]     = RawJpeg;
    m_values[Setting::RawFileType]    = 5;
    m_values[Setting::JpegHeifSwitch] = SwitchJpeg;
    m_values[Setting::ImageQuality]   = 4;
    m_values[Setting::ImageSize]      = 1;
    m_values[Setting::Iso]            = 100;
    m_values[Setting::Aperture]       = 560;
    m_values[Setting::WhiteBalance]   = WbAuto;
    m_values[Setting::ColorTemperature] = 5500;
    m_clock.start();
}

QString SimulatedCamera::displayName() const {
    return tr("Simulated camera");
}

void SimulatedCamera::open() {
    m_open = true;
    QTimer::singleShot(0, this, [this] { emit connectedChanged(true); });
}

void SimulatedCamera::close() {
    if (!m_open) return;
    m_open = false;
    emit connectedChanged(false);
}

bool SimulatedCamera::isOpen() const {
    return m_open;
}

QImage SimulatedCamera::grabLiveView() {
    if (!m_open) return {};
    return renderFrame(QSize(1024, 768), m_shotCount + 1, m_clock.elapsed() / 1000.0);
}

void SimulatedCamera::setOutputDirectory(const QString& dir) {
    m_outputDir = dir;
}

void SimulatedCamera::capture() {
    if (!m_open)      { emit captureFailed(tr("Camera not connected")); return; }
    if (m_capturing)  { emit captureFailed(tr("A capture is already in progress")); return; }
    if (m_outputDir.isEmpty() || !QDir().mkpath(m_outputDir)) {
        emit captureFailed(tr("Invalid output folder: %1").arg(m_outputDir));
        return;
    }

    m_capturing = true;
    ++m_shotCount;
    const int shot = m_shotCount;

    // Simulates shutter + USB transfer latency
    QTimer::singleShot(150, this, [this, shot] {
        m_capturing = false;

        const quint64 format = m_values.value(Setting::FileFormat);
        const bool raw  = format == Raw || format == RawJpeg || format == RawHeif;
        const bool heif = format == Heif || format == RawHeif
                          || ((format == Jpeg) && m_values.value(Setting::JpegHeifSwitch) != SwitchJpeg);
        const bool jpeg = format == RawJpeg || (format == Jpeg && !heif);

        const int scale = int(m_values.value(Setting::ImageSize));   // L = 1, M = 2, S = 3
        const QSize size(2400 / scale, 1800 / scale);
        const QImage image = renderFrame(size, shot, 0).convertToFormat(QImage::Format_RGBX64);
        const QString base = QDir(m_outputDir).filePath(QString("SIM%1").arg(shot, 5, 10, QChar('0')));
        const int quality = 40 + 15 * int(m_values.value(Setting::ImageQuality));

        QStringList files;
        auto write = [&](const QString& path, const char* format, int q) {
            QImageWriter writer(path, format);
            writer.setQuality(q);
            if (!writer.write(image)) return false;
            files << path;
            return true;
        };
        // A real ARW cannot be produced: the simulated RAW is a 16-bit TIFF
        if ((raw && !write(base + ".TIF", "tiff", -1))
            || (jpeg && !write(base + ".JPG", "jpeg", quality))
            || (heif && !write(base + ".HIF", "heic", quality))) {
            emit captureFailed(tr("Could not write the simulated files in %1").arg(m_outputDir));
            return;
        }
        emit captured(files);
    });
}

Camera::SettingState SimulatedCamera::setting(Setting s) {
    SettingState state;
    state.supported = true;
    state.writable  = true;
    state.current   = m_values.value(s);
    state.options   = optionsFor(s);
    return state;
}

bool SimulatedCamera::setSetting(Setting s, quint64 value, QString* error) {
    Q_UNUSED(error)
    m_values[s] = value;
    if (s == Setting::ColorTemperature) m_values[Setting::WhiteBalance] = WbColorTemp;   // same as the FX2
    emit settingsChanged();
    return true;
}

QImage SimulatedCamera::renderFrame(const QSize& size, int frameNumber, double phase) const {
    QImage img(size, QImage::Format_RGB32);
    img.fill(QColor(18, 18, 18));

    QPainter p(&img);
    p.setRenderHint(QPainter::Antialiasing);

    const double w = size.width(), h = size.height();

    // Film strip with Super 8 sprocket holes on the left
    const QRectF strip(w * 0.06, -10, w * 0.88, h + 20);
    p.fillRect(strip, QColor(60, 42, 25));
    const double holeW = w * 0.05, holeH = h * 0.11;
    for (int i = -1; i <= 1; ++i) {
        const QRectF hole(w * 0.09, h / 2 + i * h * 0.5 - holeH / 2, holeW, holeH);
        p.setBrush(QColor(235, 235, 225));
        p.setPen(Qt::NoPen);
        p.drawRoundedRect(hole, holeW * 0.15, holeW * 0.15);
    }

    // Picture area: a simple landscape with a sun that drifts with the frame number
    const QRectF picture(w * 0.2, h * 0.12, w * 0.68, h * 0.76);
    QLinearGradient sky(picture.topLeft(), picture.bottomLeft());
    sky.setColorAt(0, QColor(250, 190, 120));
    sky.setColorAt(1, QColor(120, 140, 170));
    p.fillRect(picture, sky);

    const double t = frameNumber * 0.15 + phase * 0.3;
    p.setBrush(QColor(255, 240, 200));
    p.drawEllipse(QPointF(picture.left() + picture.width() * (0.2 + 0.6 * (0.5 + 0.5 * qSin(t))),
                          picture.top() + picture.height() * 0.35),
                  picture.height() * 0.09, picture.height() * 0.09);

    QPainterPath hills;
    hills.moveTo(picture.bottomLeft());
    for (int x = 0; x <= 40; ++x) {
        const double fx = x / 40.0;
        hills.lineTo(picture.left() + fx * picture.width(),
                     picture.top() + picture.height() * (0.7 + 0.08 * qSin(fx * 7 + t * 0.5)));
    }
    hills.lineTo(picture.bottomRight());
    hills.closeSubpath();
    p.setBrush(QColor(60, 80, 50));
    p.drawPath(hills);

    // Frame counter
    QFont font = p.font();
    font.setPixelSize(int(h * 0.06));
    font.setBold(true);
    p.setFont(font);
    p.setPen(QColor(255, 255, 255, 220));
    p.drawText(picture.adjusted(12, 8, -12, -8), Qt::AlignRight | Qt::AlignBottom,
               QString("SIM #%1").arg(frameNumber));

    return img;
}

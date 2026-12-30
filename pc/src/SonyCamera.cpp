// Qt headers first: CRSDK/CrTypes.h defines _SIZE_T_ on macOS, which hides size_t
// from system headers included after it.
#include <QDir>
#include <QFileInfo>
#include <QProcess>
#include <QThread>
#include <QTimer>

#include "SonyCamera.h"

#include <atomic>
#include <cstring>
#include <vector>

#include "CRSDK/CameraRemote_SDK.h"
#include "CRSDK/IDeviceCallback.h"

namespace SDK = SCRSDK;

namespace {

QString hex(quint32 code) {
    return QString("0x%1").arg(code, 8, 16, QChar('0'));
}

// macOS's ptpcamerad takes exclusive ownership of any PTP camera plugged in, so the SDK
// cannot open the session. It ignores SIGTERM and launchd relaunches it at once.
void stopPtpCamera() {
    QProcess::execute("/usr/bin/pkill", { "-9", "-x", "ptpcamerad" });
}

// Size in bytes of one element of a CrDataType (array/range bits ignored).
int elementSize(SDK::CrDataType type) {
    switch (type & 0x0F) {
        case SDK::CrDataType_UInt8:  return 1;
        case SDK::CrDataType_UInt16: return 2;
        case SDK::CrDataType_UInt32: return 4;
        case SDK::CrDataType_UInt64: return 8;
        default:                     return 0;
    }
}

QList<quint32> propertyCodes(Camera::Setting s) {
    switch (s) {
        // Recent bodies may expose these per media slot instead of globally
        case Camera::Setting::FileFormat:
            return { SDK::CrDeviceProperty_FileType, SDK::CrDeviceProperty_MediaSLOT1_FileType };
        case Camera::Setting::RawFileType:
            return { SDK::CrDeviceProperty_RAW_FileCompressionType, SDK::CrDeviceProperty_MediaSLOT1_RAW_FileCompressionType };
        case Camera::Setting::JpegHeifSwitch:
            return { SDK::CrDeviceProperty_CompressionFileFormatStill };
        case Camera::Setting::ImageQuality:
            return { SDK::CrDeviceProperty_StillImageQuality, SDK::CrDeviceProperty_MediaSLOT1_ImageQuality };
        case Camera::Setting::ImageSize:
            return { SDK::CrDeviceProperty_ImageSize, SDK::CrDeviceProperty_MediaSLOT1_ImageSize };
        case Camera::Setting::Iso:          return { SDK::CrDeviceProperty_IsoSensitivity };
        case Camera::Setting::Aperture:     return { SDK::CrDeviceProperty_FNumber };
        case Camera::Setting::WhiteBalance: return { SDK::CrDeviceProperty_WhiteBalance };
        case Camera::Setting::ColorTemperature: return { SDK::CrDeviceProperty_Colortemp };
    }
    return {};
}

QString unknownValue(quint64 v) {
    return QString("? (0x%1)").arg(v, 0, 16);
}

// Value names as shown in the Sony camera menus (English)
QString formatFileType(quint64 v) {
    switch (v) {
        case SDK::CrFileType_Jpeg:    return "JPEG";
        case SDK::CrFileType_Raw:     return "RAW";
        case SDK::CrFileType_RawJpeg: return "RAW & JPEG";
        case SDK::CrFileType_RawHeif: return "RAW & HEIF";
        case SDK::CrFileType_Heif:    return "HEIF";
        default:                      return unknownValue(v);
    }
}

QString formatRawFileType(quint64 v) {
    switch (v) {
        case SDK::CrRAWFile_Uncompression: return "Uncompressed";
        case SDK::CrRAWFile_Compression:   return "Compressed";
        case SDK::CrRAWFile_LossLess:      return "Lossless Comp";
        case SDK::CrRAWFile_LossLessS:     return "Lossless Comp (S)";
        case SDK::CrRAWFile_LossLessM:     return "Lossless Comp (M)";
        case SDK::CrRAWFile_LossLessL:     return "Lossless Comp (L)";
        case SDK::CrRAWFile_Compressed_HQ: return "Compressed HQ";
        default:                           return unknownValue(v);
    }
}

QString formatJpegHeifSwitch(quint64 v) {
    switch (v) {
        case SDK::CrCompressionFileFormat_JPEG:     return "JPEG";
        case SDK::CrCompressionFileFormat_HEIF_422: return "HEIF (4:2:2)";
        case SDK::CrCompressionFileFormat_HEIF_420: return "HEIF (4:2:0)";
        default:                                    return unknownValue(v);
    }
}

QString formatImageQuality(quint64 v) {
    switch (v) {
        case SDK::CrImageQuality_ExFine:   return "Extra fine";
        case SDK::CrImageQuality_Fine:     return "Fine";
        case SDK::CrImageQuality_Standard: return "Standard";
        case SDK::CrImageQuality_Light:    return "Light";
        default:                           return unknownValue(v);
    }
}

QString formatImageSize(quint64 v) {
    switch (v) {
        case SDK::CrImageSize_L:   return "L";
        case SDK::CrImageSize_M:   return "M";
        case SDK::CrImageSize_S:   return "S";
        case SDK::CrImageSize_VGA: return "VGA";
        default:                   return unknownValue(v);
    }
}

// Same conventions as format_iso_sensitivity() in the SDK sample (PropertyValueTable.cpp)
QString formatIso(quint64 v) {
    const quint32 iso = quint32(v) & 0x00FFFFFF;
    return iso == SDK::CrISO_AUTO ? QString("ISO AUTO") : QString("ISO %1").arg(iso);
}

QString formatAperture(quint64 v) {
    const quint16 f = quint16(v);
    if (f == 0 || f == SDK::CrFnumber_Unknown || f == SDK::CrFnumber_Nothing) return "--";
    return f % 100 ? QString("F%1").arg(f / 100.0, 0, 'f', 1) : QString("F%1").arg(f / 100);
}

QString formatWhiteBalance(quint64 v) {
    switch (v) {
        case SDK::CrWhiteBalance_AWB:                    return "Auto";
        case SDK::CrWhiteBalance_Underwater_Auto:        return "Underwater Auto";
        case SDK::CrWhiteBalance_Daylight:               return "Daylight";
        case SDK::CrWhiteBalance_Shadow:                 return "Shade";
        case SDK::CrWhiteBalance_Cloudy:                 return "Cloudy";
        case SDK::CrWhiteBalance_Tungsten:               return "Incandescent";
        case SDK::CrWhiteBalance_Fluorescent:            return "Fluorescent";
        case SDK::CrWhiteBalance_Fluorescent_WarmWhite:  return "Fluor.: Warm White";
        case SDK::CrWhiteBalance_Fluorescent_CoolWhite:  return "Fluor.: Cool White";
        case SDK::CrWhiteBalance_Fluorescent_DayWhite:   return "Fluor.: Day White";
        case SDK::CrWhiteBalance_Fluorescent_Daylight:   return "Fluor.: Daylight";
        case SDK::CrWhiteBalance_Flush:                  return "Flash";
        case SDK::CrWhiteBalance_ColorTemp:              return "Color Temp./Filter";
        case SDK::CrWhiteBalance_Custom_1:               return "Custom 1";
        case SDK::CrWhiteBalance_Custom_2:               return "Custom 2";
        case SDK::CrWhiteBalance_Custom_3:               return "Custom 3";
        case SDK::CrWhiteBalance_Custom:                 return "Custom";
        default:                                         return unknownValue(v);
    }
}

QString formatColorTemp(quint64 v) {
    return v ? QString("%1 K").arg(v) : QString("--");
}

QString formatValue(Camera::Setting s, quint64 v) {
    switch (s) {
        case Camera::Setting::FileFormat:     return formatFileType(v);
        case Camera::Setting::RawFileType:    return formatRawFileType(v);
        case Camera::Setting::JpegHeifSwitch: return formatJpegHeifSwitch(v);
        case Camera::Setting::ImageQuality:   return formatImageQuality(v);
        case Camera::Setting::ImageSize:      return formatImageSize(v);
        case Camera::Setting::Iso:            return formatIso(v);
        case Camera::Setting::Aperture:       return formatAperture(v);
        case Camera::Setting::WhiteBalance:   return formatWhiteBalance(v);
        case Camera::Setting::ColorTemperature: return formatColorTemp(v);
    }
    return QString::number(v);
}

} // namespace

// ---------------------------------------------------------------------------
// Impl: owns the SDK objects and receives the SDK callbacks (on SDK threads).
// Every callback is forwarded to the GUI thread through a queued call.
// ---------------------------------------------------------------------------
struct SonyCamera::Impl : public SDK::IDeviceCallback {
    SonyCamera*               q = nullptr;
    SDK::ICrCameraObjectInfo* info = nullptr;
    SDK::CrDeviceHandle       handle = 0;
    QString                   name;
    std::atomic<bool>         sdkConnected { false };

    // GUI thread state
    bool                      open = false;
    bool                      closing = false;
    bool                      connecting = false;   // between open() and success / final failure
    int                       connectAttempt = 0;
    bool                      capturing = false;
    int                       expectedFiles = 1;
    QStringList               pendingFiles;
    QString                   outputDir;
    std::vector<CrInt8u>      liveViewBuffer;

    ~Impl() {
        if (info) info->Release();
    }

    template <typename F>
    void post(F&& f) {
        QMetaObject::invokeMethod(q, std::forward<F>(f), Qt::QueuedConnection);
    }

    void OnConnected(SDK::DeviceConnectionVersioin) override {
        sdkConnected = true;
        post([this] { q->onConnected(); });
    }
    void OnDisconnected(CrInt32u error) override {
        sdkConnected = false;
        post([this, error] { q->onDisconnected(error); });
    }
    void OnPropertyChanged() override {
        post([this] { emit q->settingsChanged(); });
    }
    void OnCompleteDownload(CrChar* filename, CrInt32u) override {
        const QString file = QString::fromUtf8(filename);
        post([this, file] { q->onFileDownloaded(file); });
    }
    void OnWarning(CrInt32u warning) override {
        post([this, warning] { emit q->logMessage(tr("Camera warning %1").arg(hex(warning))); });
    }
    void OnError(CrInt32u error) override {
        post([this, error] { q->onSdkError(error); });
    }
};

// ---------------------------------------------------------------------------

bool SonyCamera::initSdk(QString* error) {
    if (!SDK::Init()) {
        if (error) *error = tr("Could not initialise the Sony Camera Remote SDK");
        return false;
    }
    return true;
}

void SonyCamera::releaseSdk() {
    SDK::Release();
}

QList<SonyCamera*> SonyCamera::discover(QObject* parent, QString* error, bool thorough) {
    QList<SonyCamera*> cameras;

    // The timeout is for network discovery: with the default (3) the call blocks ~15 s,
    // with 0 a USB camera is still listed at once
    SDK::ICrEnumCameraObjectInfo* list = nullptr;
    auto err = SDK::EnumCameraObjects(&list, 0);
    if (thorough && (CR_FAILED(err) || !list || list->GetCount() == 0)) {
        if (list) { list->Release(); list = nullptr; }
        err = SDK::EnumCameraObjects(&list, 1);
    }
    if (CR_FAILED(err) || !list) {
        if (error) *error = CR_FAILED(err) ? tr("Camera search failed (%1)").arg(hex(err))
                                           : tr("No Sony camera found");
        return cameras;
    }

    for (CrInt32u i = 0; i < list->GetCount(); ++i) {
        const auto* src = list->GetCameraObjectInfo(i);
        if (!src) continue;

        // The enumerated objects die with the list: keep a copy, like the SDK sample does
        auto impl = std::make_unique<Impl>();
        impl->info = SDK::CreateCameraObjectInfo(
            src->GetName(), src->GetModel(), src->GetUsbPid(), src->GetIdType(),
            src->GetIdSize(), src->GetId(), src->GetConnectionTypeName(),
            src->GetAdaptorName(), src->GetPairingNecessity(), src->GetSSHsupport());
        if (!impl->info) continue;

        const QString model = QString::fromUtf8(src->GetModel());
        const QString conn  = QString::fromUtf8(src->GetConnectionTypeName());
        const QString id    = QString::fromLatin1(reinterpret_cast<const char*>(src->GetId()),
                                                  int(src->GetIdSize())).trimmed();
        impl->name = id.isEmpty() ? QString("%1 [%2]").arg(model, conn)
                                  : QString("%1 [%2 %3]").arg(model, conn, id);

        cameras << new SonyCamera(std::move(impl), parent);
    }
    list->Release();

    if (cameras.isEmpty() && error) *error = tr("No Sony camera found");
    return cameras;
}

SonyCamera::SonyCamera(std::unique_ptr<Impl> impl, QObject* parent)
    : Camera(parent)
    , d(std::move(impl))
{
    d->q = this;
}

SonyCamera::~SonyCamera() {
    d->connecting = false;   // no signal to a window being destroyed
    close();
}

QString SonyCamera::displayName() const {
    return d->name;
}

namespace {
// macOS (ptpcamerad) often grabs the camera again between our kill and the SDK opening it,
// so a single Connect() frequently fails: retry a few times before giving up
constexpr int kConnectAttempts = 5;
constexpr int kConnectRetryDelayMs = 1500;
}

void SonyCamera::open() {
    if (d->open || d->handle || d->connecting) return;
    d->connecting = true;
    d->connectAttempt = 0;
    emit logMessage(tr("Connecting to %1…").arg(d->name));
    startConnect();
}

void SonyCamera::startConnect() {
    if (!d->connecting || d->handle) return;
    ++d->connectAttempt;

    stopPtpCamera();
    QThread::msleep(200);   // let the kernel release the USB interface held by ptpcamerad
    stopPtpCamera();        // launchd may already have respawned it

    // Same arguments as the SDK's RemoteCli sample (user "admin", empty password and fingerprint)
    const auto err = SDK::Connect(d->info, d.get(), &d->handle,
                                  SDK::CrSdkControlMode_Remote, SDK::CrReconnecting_ON,
                                  "admin", "", "", 0);
    if (CR_FAILED(err)) {
        d->handle = 0;
        connectFailed(err, tr("The camera refused the connection (%1). Check that "
                              "PC Remote is On with USB as the connection method.").arg(hex(err)));
        return;
    }
    // Success is reported asynchronously by OnConnected(), failure by OnError()

    // Keep ptpcamerad away until the SDK owns the USB interface (15 s at most)
    auto* guard = new QTimer(this);
    guard->setInterval(100);
    connect(guard, &QTimer::timeout, this, [this, guard, ticks = 0]() mutable {
        if (d->open || !d->handle || ++ticks > 150) {
            guard->stop();
            guard->deleteLater();
            return;
        }
        stopPtpCamera();
    });
    guard->start();
}

void SonyCamera::connectFailed(quint32 code, const QString& message) {
    if (d->handle) {
        SDK::ReleaseDevice(d->handle);
        d->handle = 0;
    }
    if (!d->connecting) return;   // close() was called meanwhile

    if (d->connectAttempt < kConnectAttempts) {
        emit logMessage(tr("Connection attempt %1/%2 failed (%3), retrying…")
                            .arg(d->connectAttempt).arg(kConnectAttempts).arg(hex(code)));
        QTimer::singleShot(kConnectRetryDelayMs, this, [this] { startConnect(); });
        return;
    }
    d->connecting = false;
    emit errorOccurred(message);
}

void SonyCamera::close() {
    if (!d->handle) {
        if (d->connecting) {   // waiting for a retry: cancel it
            d->connecting = false;
            emit errorOccurred(tr("Connection cancelled"));
        }
        return;
    }
    const bool wasConnecting = d->connecting;
    d->connecting = false;

    const bool wasOpen = d->open;
    d->closing = true;
    d->open = false;
    d->capturing = false;

    SDK::Disconnect(d->handle);
    // OnDisconnected() must arrive before the device can be released
    for (int i = 0; i < 60 && d->sdkConnected; ++i)
        QThread::msleep(50);
    SDK::ReleaseDevice(d->handle);
    d->handle = 0;
    d->closing = false;

    if (wasOpen) emit connectedChanged(false);
    else if (wasConnecting) emit errorOccurred(tr("Connection cancelled"));
}

bool SonyCamera::isOpen() const {
    return d->open;
}

void SonyCamera::onConnected() {
    if (!d->handle || d->closing) return;
    d->open = true;
    d->connecting = false;
    if (d->connectAttempt > 1)
        emit logMessage(tr("Connected on attempt %1").arg(d->connectAttempt));
    applyPcRemoteDefaults();
    emit logMessage(tr("Camera connected: %1").arg(d->name));
    emit connectedChanged(true);
}

void SonyCamera::onDisconnected(quint32 reason) {
    if (d->closing || !d->handle) return;   // expected, close() handles it
    if (!d->open && d->connecting) {        // dropped while connecting: retry
        connectFailed(reason, tr("Camera disconnected while connecting (%1)").arg(hex(reason)));
        return;
    }
    const bool wasOpen = d->open;
    d->open = false;
    d->capturing = false;
    SDK::ReleaseDevice(d->handle);
    d->handle = 0;
    emit errorOccurred(tr("Camera disconnected (%1)").arg(hex(reason)));
    if (wasOpen) emit connectedChanged(false);
}

void SonyCamera::onSdkError(quint32 code) {
    if (d->capturing) {
        d->capturing = false;
        emit captureFailed(tr("Camera error during capture (%1)").arg(hex(code)));
    } else if (!d->open && d->handle) {
        // Error before OnConnected: the connection attempt failed
        if (code == SDK::CrError_Connect_TimeOut)
            connectFailed(code, tr("Connection failed (%1): the camera did not answer. Another program "
                                   "may hold it (Image Capture, Photos), or USB Streaming is on").arg(hex(code)));
        else
            connectFailed(code, tr("Connection failed (%1)").arg(hex(code)));
    } else {
        emit logMessage(tr("Camera error %1").arg(hex(code)));
    }
}

void SonyCamera::applyPcRemoteDefaults() {
    // Shutter and settings driven from the PC, not from the camera dials
    SDK::CrDeviceProperty priority;
    priority.SetCode(SDK::CrDeviceProperty_PriorityKeySettings);
    priority.SetCurrentValue(SDK::CrPriorityKey_PCRemote);
    priority.SetValueType(SDK::CrDataType_UInt32Array);
    SDK::SetDeviceProperty(d->handle, &priority);

    // Captured stills are transferred to the Mac
    SDK::CrDeviceProperty destination;
    destination.SetCode(SDK::CrDeviceProperty_StillImageStoreDestination);
    destination.SetCurrentValue(SDK::CrStillImageStoreDestination_HostPC);
    destination.SetValueType(SDK::CrDataType_UInt16);
    const auto err = SDK::SetDeviceProperty(d->handle, &destination);
    if (CR_FAILED(err))
        emit logMessage(tr("Could not set Still Img. Save Dest. to PC Only (%1): set it in the camera menu.")
                            .arg(hex(err)));

    if (!d->outputDir.isEmpty()) setOutputDirectory(d->outputDir);
}

QImage SonyCamera::grabLiveView() {
    if (!d->open) return {};

    SDK::CrImageInfo info;
    if (CR_FAILED(SDK::GetLiveViewImageInfo(d->handle, &info)) || info.GetBufferSize() == 0)
        return {};

    d->liveViewBuffer.resize(info.GetBufferSize());
    SDK::CrImageDataBlock block;
    block.SetSize(info.GetBufferSize());
    block.SetData(d->liveViewBuffer.data());

    if (CR_FAILED(SDK::GetLiveViewImage(d->handle, &block)) || block.GetImageSize() == 0)
        return {};   // includes CrWarning_Frame_NotUpdated

    return QImage::fromData(block.GetImageData(), int(block.GetImageSize()), "JPEG");
}

void SonyCamera::setOutputDirectory(const QString& dir) {
    d->outputDir = dir;
    if (!d->open || dir.isEmpty()) return;

    QDir().mkpath(dir);
    QByteArray path = QDir::toNativeSeparators(QDir(dir).absolutePath()).toUtf8();
    QByteArray prefix = "S8_";
    const auto err = SDK::SetSaveInfo(d->handle, path.data(), prefix.data(), SDK::CrSETSAVEINFO_AUTO_NUMBER);
    if (CR_FAILED(err))
        emit logMessage(tr("SetSaveInfo failed (%1)").arg(hex(err)));
}

int SonyCamera::filesPerShot() {
    const quint64 type = setting(Setting::FileFormat).current;
    return (type == SDK::CrFileType_RawJpeg || type == SDK::CrFileType_RawHeif) ? 2 : 1;
}

void SonyCamera::capture() {
    if (!d->open)     { emit captureFailed(tr("Camera not connected")); return; }
    if (d->capturing) { emit captureFailed(tr("A capture is already in progress")); return; }

    d->expectedFiles = filesPerShot();
    d->pendingFiles.clear();
    d->capturing = true;

    auto err = SDK::SendCommand(d->handle, SDK::CrCommandId_Release, SDK::CrCommandParam_Down);
    if (CR_FAILED(err)) {
        d->capturing = false;
        emit captureFailed(tr("Shutter release refused (%1)").arg(hex(err)));
        return;
    }
    // Same timing as the SDK sample: shutter up 35 ms after shutter down
    QTimer::singleShot(35, this, [this] {
        if (d->handle) SDK::SendCommand(d->handle, SDK::CrCommandId_Release, SDK::CrCommandParam_Up);
    });
}

void SonyCamera::onFileDownloaded(const QString& file) {
    QString path = file;
    if (QFileInfo(path).isRelative() && !d->outputDir.isEmpty())
        path = QDir(d->outputDir).filePath(path);

    if (!d->capturing) {
        emit logMessage(tr("File received outside a capture: %1").arg(path));
        return;
    }
    d->pendingFiles << path;
    if (d->pendingFiles.size() >= d->expectedFiles) {
        d->capturing = false;
        emit captured(d->pendingFiles);
    }
}

Camera::SettingState SonyCamera::setting(Setting s) {
    SettingState state;
    if (!d->open) return state;

    QList<quint32> codes = propertyCodes(s);
    std::vector<CrInt32u> codeArray(codes.begin(), codes.end());

    SDK::CrDeviceProperty* props = nullptr;
    CrInt32 count = 0;
    if (CR_FAILED(SDK::GetSelectDeviceProperties(d->handle, CrInt32u(codeArray.size()), codeArray.data(), &props, &count)) || !props)
        return state;

    // Several codes can describe the same setting (global / per slot): keep the
    // supported one that can be written and offers the most values
    const SDK::CrDeviceProperty* prop = nullptr;
    auto score = [](const SDK::CrDeviceProperty& p) {
        return (p.IsSetEnableCurrentValue() ? 1000000 : 0) + int(p.GetSetValueSize() + p.GetValueSize());
    };
    for (CrInt32 i = 0; i < count; ++i) {
        if (!codes.contains(props[i].GetCode())) continue;
        if (props[i].GetPropertyEnableFlag() == SDK::CrEnableValue_NotSupported) continue;
        if (!prop || score(props[i]) > score(*prop)) prop = &props[i];
    }

    if (prop) {
        state.supported = true;
        state.writable  = prop->IsSetEnableCurrentValue();
        state.current   = prop->GetCurrentValue();

        const int size = elementSize(prop->GetValueType());
        const bool isArray = prop->GetValueType() & SDK::CrDataType_ArrayBit;
        // Values the camera accepts for a write; fall back to the readable list
        const CrInt8u* values = prop->GetSetValueSize() ? prop->GetSetValues() : prop->GetValues();
        const CrInt32u bytes  = prop->GetSetValueSize() ? prop->GetSetValueSize() : prop->GetValueSize();

        const bool isRange = prop->GetValueType() & SDK::CrDataType_RangeBit;
        auto element = [&](CrInt32u index) {
            quint64 v = 0;
            std::memcpy(&v, values + index * size, size);   // little-endian, like the SDK sample
            return v;
        };

        if (isArray && size > 0 && values) {
            for (CrInt32u i = 0; (i + 1) * size <= bytes; ++i)
                state.options << Option { formatValue(s, element(i)), element(i) };
        } else if (isRange && size > 0 && values && bytes >= 2u * size) {
            // Range: min, max and (optionally) step, e.g. Color Temperature 2500–9900 K by 100 K
            const quint64 min = element(0), max = element(1);
            quint64 step = bytes >= 3u * size ? element(2) : 0;
            if (step == 0) step = s == Setting::ColorTemperature ? 100 : 1;
            if (max >= min && (max - min) / step < 1000) {
                for (quint64 v = min; v <= max; v += step)
                    state.options << Option { formatValue(s, v), v };
            }
        }
        bool currentListed = false;
        for (const auto& o : state.options) currentListed |= (o.value == state.current);
        if (!currentListed)
            state.options.prepend(Option { formatValue(s, state.current), state.current });
    }

    SDK::ReleaseDeviceProperties(d->handle, props);
    return state;
}

bool SonyCamera::setSetting(Setting s, quint64 value, QString* error) {
    if (!d->open) {
        if (error) *error = tr("Camera not connected");
        return false;
    }

    // A color temperature only applies in Color Temp./Filter white balance: switch to it first
    if (s == Setting::ColorTemperature) {
        const SettingState wb = setting(Setting::WhiteBalance);
        if (wb.supported && wb.current != SDK::CrWhiteBalance_ColorTemp) {
            if (!setSetting(Setting::WhiteBalance, SDK::CrWhiteBalance_ColorTemp, error))
                return false;
            // Give the camera a moment to make the color temperature writable
            for (int i = 0; i < 10 && !setting(Setting::ColorTemperature).writable; ++i)
                QThread::msleep(100);
        }
    }

    // Find which code and data type the camera uses for this setting
    QList<quint32> codes = propertyCodes(s);
    std::vector<CrInt32u> codeArray(codes.begin(), codes.end());
    SDK::CrDeviceProperty* props = nullptr;
    CrInt32 count = 0;
    quint32 code = 0;
    SDK::CrDataType type = SDK::CrDataType_Undefined;
    if (CR_SUCCEEDED(SDK::GetSelectDeviceProperties(d->handle, CrInt32u(codeArray.size()), codeArray.data(), &props, &count)) && props) {
        // Same choice as setting(): the writable code offering the most values
        CrInt32u best = 0;
        for (CrInt32 i = 0; i < count; ++i) {
            const auto& p = props[i];
            if (!codes.contains(p.GetCode()) || !p.IsSetEnableCurrentValue()) continue;
            const CrInt32u size = p.GetSetValueSize() + p.GetValueSize() + 1;
            if (size > best) {
                best = size;
                code = p.GetCode();
                type = p.GetValueType();
            }
        }
        SDK::ReleaseDeviceProperties(d->handle, props);
    }
    if (!code) {
        if (error) *error = tr("%1 cannot be changed right now (check the camera dials and shooting mode)").arg(settingName(s));
        return false;
    }

    SDK::CrDeviceProperty prop;
    prop.SetCode(code);
    prop.SetCurrentValue(value);
    prop.SetValueType(type);
    const auto err = SDK::SetDeviceProperty(d->handle, &prop);
    if (CR_FAILED(err)) {
        if (error) *error = tr("The camera refused %1 (%2)").arg(settingName(s), hex(err));
        return false;
    }
    return true;
}

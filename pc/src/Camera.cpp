#include "Camera.h"

Camera::Camera(QObject* parent)
    : QObject(parent)
{
}

// Labels follow the Sony menu names
QString Camera::settingName(Setting s) {
    switch (s) {
        case Setting::FileFormat:     return tr("File Format");
        case Setting::RawFileType:    return tr("RAW File Type");
        case Setting::JpegHeifSwitch: return tr("JPEG/HEIF Switch");
        case Setting::ImageQuality:   return tr("JPEG/HEIF Quality");
        case Setting::ImageSize:      return tr("JPEG/HEIF Image Size");
        case Setting::Iso:            return tr("ISO");
        case Setting::Aperture:       return tr("Aperture");
        case Setting::WhiteBalance:   return tr("White Balance");
        case Setting::ColorTemperature: return tr("Color Temperature");
    }
    return {};
}

bool Camera::isCaptureFormat(Setting s) {
    switch (s) {
        case Setting::FileFormat: case Setting::RawFileType: case Setting::JpegHeifSwitch:
        case Setting::ImageQuality: case Setting::ImageSize:
            return true;
        default:
            return false;
    }
}

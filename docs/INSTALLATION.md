# Installation and hardware

[← Back to the overview](../README.md)

The `./install.sh` script does the whole installation. To update: `git pull && ./install.sh`. The steps below are for installing by hand.

## Requirements

- Arduino IDE + the **AccelStepper** library (Library Manager)
- Qt 6: `brew install qt`
- FFmpeg: `brew install ffmpeg`
- CMake ≥ 3.21: `brew install cmake`
- Sony Camera Remote SDK v2, to be downloaded from Sony and copied to `pc/third_party/SonyCrSDK/` (see below). Only needed to use the FX2
- LibRaw, to make videos from RAW files: `brew install libraw` (provides `dcraw_emu`)

## Sony Camera Remote SDK

The SDK can be downloaded from the Sony Developer portal after accepting its terms. In the Mac archive, `RemoteCli.zip` contains the files you need:

```
RemoteCli.zip                     →  pc/third_party/SonyCrSDK/
├── app/CRSDK/*.h                 →  include/CRSDK/
└── external/crsdk/*              →  lib/   (libCr_Core.dylib, libmonitor_protocol*.dylib, CrAdapter/)
```

Without the SDK, the app still builds, but only the simulated camera is available.

### FX2 settings

- Network › PC Remote Function › PC Remote: **On**, connection method **USB**
- **USB Streaming**: **Off**, otherwise the camera presents itself as a webcam and refuses the connection ("camera was not ready"). Once plugged in, the camera says that it is connected over USB and asks you to run an app that supports remote operation.
- macOS (`ptpcamerad`) takes over any PTP camera that is plugged in: the app stops that process when it connects. Close Image Capture and Photos.
- Plug the USB-C cable into the Mac, then click *Search* in the *Connection* tab
- The app gives the PC priority over the camera's own controls and asks for photos to be saved on the Mac

## Build (macOS)

```bash
cd pc
cmake -B build -DCMAKE_PREFIX_PATH=/opt/homebrew/opt/qt
cmake --build build -j$(sysctl -n hw.ncpu)
open build/Super8Scanner.app
```

The build produces `build/Super8Scanner.app`. The Sony SDK libraries are copied to `Super8Scanner.app/Contents/Frameworks/` (USB plug-ins in `CrAdapter/`). The SDK looks for these plug-ins in `Contents/Frameworks/CrAdapter`, relative to the executable's folder: a symbolic link created by the build points there.

## Flashing the Arduino

The `./flash_arduino.sh` script installs `arduino-cli` and AccelStepper, finds the port and uploads the firmware. To do it by hand:

1. Open `scanner_firmware/scanner_firmware.ino` in the Arduino IDE.
2. Install **AccelStepper**.
3. Select the **Arduino Uno** board and the right port, then Upload.

The encoder and the `z` / `e` / `t` keys of the serial monitor keep working alongside the [serial protocol](PROTOCOL.md).

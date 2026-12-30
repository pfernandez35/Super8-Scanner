# Super 8 Scanner

**A Super 8 projector turned into a film scanner: an Arduino-driven motor moves the film, a Sony FX2 photographs every frame, and a macOS app assembles the video.**

![C++17](https://img.shields.io/badge/C%2B%2B-17-00599C) ![Qt 6](https://img.shields.io/badge/Qt-6-41CD52) ![Arduino Uno](https://img.shields.io/badge/Arduino-Uno-00979D) ![macOS](https://img.shields.io/badge/macOS-000000)

![The scanner at work: projector, macro lens, camera and on-screen preview](docs/media/machine.gif)

▶ [Watch the full demo (47 s, no sound)](docs/media/demo.mp4)

## The result

| | |
|---|---|
| ![Mountain landscape scanned from a Super 8 film](docs/media/frame-mountain.jpg) | ![Domed church scanned from a Super 8 film](docs/media/frame-dome.jpg) |

![Animated excerpt of the scanned film](docs/media/result.gif)

*Images taken from the film edited in and exported from DaVinci Resolve.*

## How it works

![The projector's film gate facing the macro lens](docs/media/macro-gate.jpg)

The projection lens is removed. In its place, a camera with a macro lens looks straight at the gate, where the film is lit from behind.

```mermaid
flowchart LR
    A["macOS app<br/>C++ / Qt 6"] -- "USB serial commands" --> B["Arduino Uno"]
    B -- "step pulses" --> C["TB6600 driver<br/>stepper motor"]
    C --> D["Super 8 projector<br/>moves frame by frame"]
    D -- "backlit frame" --> E["Sony FX2<br/>macro lens"]
    E -- "live view + photos (USB)" --> A
    A --> F["H.264, HEVC, ProRes,<br/>DNxHR or FFV1 video"]
```

1. **The motor never stops.** The projector's original mechanism makes the film jump by one frame, then holds it still.
2. **The app watches the live view.** It spots the jump, then waits until the picture is truly still.
3. **The camera takes the photo**, which is transferred to the Mac and numbered (`frame_000001`, `frame_000002`…).
4. **The app assembles the photos** into a video: RAW development, orientation, LUTs and FFmpeg encoding.

### The hard part: knowing when to shoot

Counting motor steps is not enough: if the number of steps per frame is slightly off, the error adds up until a photo is taken while the film is jumping.

So the [motion detector](pc/src/MotionDetector.cpp) relies on the picture itself:

- each live view image is reduced to 64 × 48 greyscale pixels, then compared with the previous one;
- the thresholds adapt to the image noise, measured before the motor starts;
- stillness is judged against a reference image for at least 200 ms, which also reveals a slow slide that is invisible from one image to the next;
- the step count remains as a safety net: if no jump is seen although the Arduino has counted three, the app takes the photo and reports it.

## Performance

### On the real machine

Values displayed by the app during the scan shown in the demo, after 70 frames:

| Measurement | Value |
|---|---|
| Scan rate | **3.12 s per frame**, or about 19 frames per minute |
| Camera share (shutter and transfer) | **0.49 s per frame** |
| 15 m (50 ft) reel: about 3,600 frames, 3 min 20 s at 18 fps | about **3 h 10 min**, calculated |

The camera therefore takes only 16% of the cycle: **film transport is what limits the speed**. The motor needs about 6,300 steps per frame. Reducing that number (driver microstepping, gear ratio) is the first way to go faster.

### In simulation

Measured on a MacBook Pro M1 Pro, without the hardware:

| Test | Result |
|---|---|
| Jump detection, 4 scenarios of 300 jumps (12 to 30 fps, two noise levels) | **1,200 jumps out of 1,200**, no shot during a movement, no duplicate |
| Delay between the film stopping and the shot | 200 ms (250 ms with a 12 fps live view) |
| Processing per live view image | about 0.1 ms |
| Complete scan with simulated camera and Arduino | 50 frames out of 50, none skipped |
| Encoding 40 16-bit TIFF frames of 2400 × 1800 | H.264: 2.2 s · ProRes 422 HQ: 0.8 s · FFV1 RGB 16-bit: 0.6 s |

The simulated jumps use real images from the film, with added sliding and noise. They validate the algorithm, not the mechanics: the rate of missed frames over a whole reel has not been measured yet.

## The app

- **Two scan modes**: continuous, or stop and go with a settling time.
- **Camera settings from the Mac**: format, ISO, aperture, white balance.
- **Error recovery**: if a photo fails, the scan pauses on the same frame. An interrupted scan resumes after the frames already saved.
- **Lossless from end to end if needed**, from RAW to FFV1 RGB 16-bit.
- **`.cube`, `.ilut` and `.olut` LUTs**, previewed live and applied on export.
- **12 video formats**, from H.264 for sharing to ProRes 4444 XQ for editing.

## Hardware

| Part | Role |
|---|---|
| Super 8 projector | Film transport and light |
| Stepper motor + TB6600 driver | Drives the mechanism |
| Arduino Uno | Motor control ([firmware](scanner_firmware/scanner_firmware.ino), wiring at the top of the file) |
| Rotary encoder | Manual film advance |
| Sony ILME-FX2 + macro lens | Takes the photos |
| Mac | App, storage and encoding |

## Try it

You need a Mac. The script installs the dependencies (Homebrew, Qt, CMake, FFmpeg, LibRaw), builds the app and copies it to the Applications folder.

```bash
git clone https://github.com/pfernandez35/Super8-Scanner.git
cd Super8-Scanner
./install.sh
```

**Without the hardware**: in the *Connection* tab, choose *Simulated camera* to explore the preview, the settings and test shots. Running a scan requires an Arduino Uno with the firmware.

**With the scanner**: install the [Sony SDK](docs/INSTALLATION.md#sony-camera-remote-sdk) first, plug in the Arduino and flash the firmware with `./flash_arduino.sh`, then follow the [FX2 settings](docs/INSTALLATION.md#fx2-settings).

## Code overview

| File | Role |
|---|---|
| [`scanner_firmware/`](scanner_firmware/scanner_firmware.ino) | Motor, encoder and serial protocol |
| [`ScanManager`](pc/src/ScanManager.cpp) | Scan loop: state machine, pausing, resuming |
| [`MotionDetector`](pc/src/MotionDetector.cpp) | Film jump detection |
| [`SonyCamera`](pc/src/SonyCamera.cpp) / [`SimulatedCamera`](pc/src/SimulatedCamera.cpp) | Two cameras behind one interface |
| [`ArduinoController`](pc/src/ArduinoController.cpp) | Serial link with the firmware |
| [`VideoEncoder`](pc/src/VideoEncoder.cpp) | Photo development and FFmpeg encoding |
| [`ColorLut`](pc/src/ColorLut.cpp) | LUT loading and processing |
| [`MainWindow`](pc/src/MainWindow.cpp) | User interface |

## Documentation

- [Installation and hardware](docs/INSTALLATION.md): requirements, Sony SDK, FX2 settings, build, Arduino
- [Usage](docs/USAGE.md): scanning steps, modes, export, LUTs
- [Serial protocol](docs/PROTOCOL.md): the commands between the Mac and the Arduino

The Sony Camera Remote SDK belongs to Sony and is not provided here: to use the FX2, [download it from Sony](docs/INSTALLATION.md#sony-camera-remote-sdk) before running `./install.sh`.

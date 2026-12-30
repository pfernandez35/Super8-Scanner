# Usage

[← Back to the overview](../README.md)

The photo format is chosen **at capture time** (*Capture* tab), the video format **after the scan** (*Export* tab).

1. **Connection**: choose the Uno's `cu.usbmodem…` port, then the camera (or *Simulated camera*).
2. **Motor**: adjust *Steps per frame* until *+1 frame* advances the film by exactly one frame. Check in the live view, with the *Framing guides*.
3. **Capture**: switch to M mode and manual focus, set a fixed white balance, choose the capture format, then take a *Test shot*. The names match the Sony menus:
   - *File Format*: RAW, RAW & JPEG, RAW & HEIF, JPEG, HEIF
   - *RAW File Type*: Uncompressed, Lossless Comp (L/M/S), Compressed (lossy)
   - *JPEG/HEIF Switch*: JPEG, HEIF (4:2:0), HEIF (4:2:2)
   - *JPEG/HEIF Quality*: Extra fine, Fine, Standard, Light
   - *JPEG/HEIF Image Size*: L, M, S

   - *White Balance* and *Color Temperature* (*Exposure* group): choosing a temperature in kelvins (in steps of 100 K) automatically switches the white balance to *Color Temp./Filter*

   Only the values the camera currently offers are shown. A line below sums up the files produced for each frame.
4. **Scan**: enter a film name and a number of frames (0 = until stopped), then *Start*.
5. **Export**: choose the frame rate, source and video format, then *Encode video* (or automatic encoding at the end of the scan).

The simulated camera cannot produce a real ARW: it replaces the RAW with a 16-bit TIFF (`.TIF`).

Files are organised by film:

```
~/Movies/Super8/<film>/
├── frames/frame_000001.arw …   (+ .jpg / .hif depending on File Format)
├── frames_tiff/                developed 16-bit TIFFs (RAW or HEIF source)
├── tests/                      test shots
└── <film>.mp4 | .mov | .mkv    assembled video
```

## Sleep

During a scan (pauses included), the app prevents the Mac and its display from sleeping automatically, and macOS from slowing the app down in the background (*App Nap*). Closing the lid, choosing *Sleep* or draining the battery still puts the Mac to sleep. Camera sleep is turned off in the camera's own menus.

## Scan loop

There are two modes, chosen in the *Scan* tab (*Mode*):

**Continuous** (for an intermittent movement: claw or Geneva drive). The motor turns without stopping. At each frame jump, the Arduino sends `RSP:FRAME`. The photo is taken while the film is still, before the next jump.
- If the camera is slower than the motor, film frames are **skipped** and reported in the log. The *Scan* tab shows the camera time per frame and the highest speed without losses. Set *Max speed* (*Motor* tab) below it.
- With *Wait for the camera*, no frame is ever skipped. If the camera is late, the motor brakes and waits at the *Hold point*, which must be placed before the claw moves the film. To avoid braking at every frame, the acceleration must be high enough: the app warns you if it is too low.
- *Settle time* is the wait between the frame jump and the photo. In continuous mode, use 0 or a few tens of ms.

*Frame trigger* chooses what times the photos in continuous mode: the Arduino's step count, or film jump detection in the live view. The second option does not drift, and does not use *Wait for the camera*. It does not work with the simulated camera, whose picture never stands still.

**Stop and go**:

1. Capture the frame in the gate
2. Rename the received files to `frame_NNNNNN.<ext>`
3. Advance one frame (`CMD:FRAME:1`) and wait for `RSP:DONE`
4. Settling pause (adjustable)
5. Back to step 1, until the requested number of frames is reached or the scan is stopped

If a capture fails (no image after 15 s) or the motor refuses to move, the scan pauses on the same frame. *Resume* retries the step that failed. Starting a scan on an existing film automatically continues after the frames already there.

## Video export

**Source**: the files the video is made from.

| Source | Processing |
|--------|------------|
| Auto   | the best source available: RAW > TIFF > HEIF > JPEG |
| RAW (.ARW) | developed to 16-bit TIFF with LibRaw (`dcraw_emu`: camera white balance, sRGB, AHD demosaicing). If LibRaw cannot read a file or is not installed, macOS `sips` takes over, but in 8 bits only. |
| TIFF (.TIF) | read directly (for example RAW files developed elsewhere and exported as `frame_NNNNNN.tif`) |
| HEIF (.HIF) | converted to 16-bit TIFF by FFmpeg (the 10 bits are kept) |
| JPEG (.JPG) | read directly (8-bit 4:2:0) |

Development runs on several cores. The TIFFs are kept in `frames_tiff/` and reused for the next encode. Frames are never deleted after encoding.

**Orientation**: flip applied to the preview (live view and photos) and to the video. The default is *Flip vertically*, because the camera sees the film upside down. *Rotate 180°* would mirror the picture with this setup. The photos and the TIFFs in `frames_tiff/` are not modified.

### LUTs

A single list holds one or more LUTs (*Add LUTs…*):

- `.cube` (1D or 3D, input range 0-1)
- DaVinci Resolve `.ilut` (1D, 16384 lines, 14-bit)
- DaVinci Resolve `.olut` (1D, 4096 lines, 12-bit)

On each row, *Apply* turns the LUT on (*✓ Applied*) or off, ▲ ▼ change the order and ✕ removes it from the list (the file is kept). Active LUTs are applied from top to bottom to the preview, the video player and the next export (in 16-bit RGB). By default, `.ilut` files are placed first and `.olut` files last.

**Automatic detection**: LUTs from the **scan folder** (the film folder, its `LUTs` and `frames` subfolders, and the chosen *Folder* with its `LUTs` subfolder) are added to the list **without being turned on**. If another video is selected in the player, LUTs come from **that video's folder** (and its `LUTs` subfolder) instead.

- Detection runs at launch, when the film or video changes, and when you return to the app. The list holds 30 LUTs at most. No scan is needed.
- When the folder changes, LUTs that were detected elsewhere and are off leave the list. Those added by hand or turned on stay.
- An identical copy is only added once.
- A removed LUT is not added again automatically while you stay on the same folder and the app stays open, except with *Detect*.
- If you pick a film's own folder with *…* (it contains `frames`), *Folder* and *Film name* are filled in automatically.

The photos and the TIFFs in `frames_tiff/` are not modified: you can change LUTs and export again without rescanning. Each LUT expects a specific kind of picture (Rec.709 / sRGB, log, negative…). Two LUTs that invert the picture cancel each other out. `.ilut` / `.olut` files whose columns differ are rejected. If an active LUT is missing or invalid, the export is refused.

### Video formats

YUV output is tagged BT.709, limited range.

| Format | Profile | Sampling | Container |
|--------|---------|----------|-----------|
| H.264 | High | 4:2:0 8-bit | MP4 |
| H.264 | High 4:4:4 Predictive, lossless | 4:4:4 8-bit | MP4 |
| HEVC (H.265) | Main 10 | 4:2:0 10-bit | MP4 |
| HEVC (H.265) | Main 4:2:2 10 | 4:2:2 10-bit | MOV |
| HEVC (H.265) | Main 4:4:4 10 | 4:4:4 10-bit | MOV |
| HEVC (H.265) | Main 4:4:4 10, lossless | 4:4:4 10-bit | MKV |
| Apple ProRes | 422 HQ | 4:2:2 10-bit | MOV |
| Apple ProRes | 4444 / 4444 XQ | 4:4:4 10-bit | MOV |
| Avid DNxHR | 444 | 4:4:4 10-bit | MOV |
| FFV1 | v3, lossless | YUV 4:4:4 10-bit | MKV |
| FFV1 | v3, lossless | RGB 16-bit | MKV |

For the highest quality from end to end: *RAW File Type* Uncompressed or Lossless Comp, RAW source, then FFV1 RGB 16-bit (lossless, for archiving) or Apple ProRes 4444 XQ (for editing).

## Watching the video in the app

Active LUTs are shown live in the player, on a reduced picture and without modifying the file. Each export records its LUTs in the video (metadata comment): a video that already contains some is played as is, so they are not applied twice.

As soon as the film folder contains a video, *Show video* appears above the preview, **only in the *Export* tab** (the other tabs always show the preview). Tick it to show the video instead of the live view, untick it to hide it. If there are several videos, a list lets you choose (most recent first).

To watch another video, choose it in *View another video* (*Export* tab): it is added to the list, with the active LUTs. *Encode video* always uses the film's photos. The video is hidden during a scan or an encode. macOS plays neither MKV (FFV1, lossless HEVC) nor DNxHR: in that case, use *Open in another app*.

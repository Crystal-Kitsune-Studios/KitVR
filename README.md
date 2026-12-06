# KitVR

Open-source PC-to-Quest streaming, in the spirit of Virtual Desktop.
Targets Quest 2, 3 and 3S. The PC server runs on Windows and Linux.

## Layout

```
crates/proto    wire protocol (no dependencies, fully unit tested)
crates/core     platform-neutral traits: CaptureSource, VideoEncoder, InputInjector
crates/server   PC server binary; bridge.rs streams via ffmpeg, platform/ holds native backends
crates/desktop  optional Windows/Linux GUI for configuring and starting the PC server
linux/vklayer   Vulkan layer that captures vrcompositor frames on Linux (see linux/README.md)
quest/          Android NDK + OpenXR client (see quest/README.md)
docs/PROTOCOL.md  normative protocol description
SECURITY.md     supported versions and how to report vulnerabilities
```

## Quick start (test pattern, no capture needed)

You need Rust, ffmpeg on your PATH, and a Quest with developer mode enabled.

1. On the PC (Windows or Linux), allow TCP 9943 and UDP 9944 through the firewall, plus TCP
   9947 for temporary pairing, then:

   ```
   cargo test --workspace
   cargo run -p kitvr-server --release
   ```

   This streams ffmpeg's test pattern with software HEVC encoding, so it works on any machine.
   Set `KITVR_FFMPEG` if ffmpeg is not on PATH. On first run, the server creates a private pairing
   key. Start a temporary pairing window with `kitvr-server --pair` or **Pair a Quest** in KitVR
   Desktop, then enter the six-digit code on the Quest. It expires after two minutes or five
   attempts. The Quest saves the strong key in app-private storage for future connections. The original
   `kitvr-server --show-pairing-key` workflow remains available for older clients.
   KitVR Desktop lists headsets paired with the updated app by model and app-generated UUID.
   New pairings use independent keys and can be revoked in **Paired devices**. Revoking a device
   also rotates the older shared key, so all shared-key clients must pair again. Other individually
   paired devices remain authorized. Older clients without device metadata appear as unnamed headsets.
   Pair older connections again to give them individual credentials.

2. Build and install the Quest app, launch it, and select **Find PCs** to discover the server.
  You can still enter the PC's IP address manually. See [quest/README.md](quest/README.md).

3. Stream your desktop instead of the test pattern, with a hardware encoder:

   ```
   cargo run -p kitvr-server --release -- --source desktop --encoder hevc_nvenc
   ```

   Encoders: `hevc_nvenc` (NVIDIA), `hevc_amf` (AMD, Windows), `hevc_qsv` (Intel),
   `hevc_vaapi` (AMD/Intel, Linux), `libx265` (CPU). Desktop capture uses `gdigrab` on Windows
   and `x11grab` on Linux X11. On Wayland, select a screen or window in the desktop
   screen-sharing dialog. Wayland capture requires PipeWire, a ScreenCast-capable
   xdg-desktop-portal backend, `gst-launch-1.0`, and the GStreamer `pipewiresrc`,
   `videoconvert`, `videoscale`, `videorate`, `queue`, and `fdsink` plugins.
   If desktop detail breaks up at low bitrates, try a higher bitrate (for example
   `--bitrate-kbps 20000` at 1280x720) if your network can sustain it.
   The default is 20000 kbps. If the Quest reports repeated lost frames, lower the bitrate;
   a 12000 kbps setting streamed without further loss in a Quest 2 test.
   Width and height must be even, nonzero 16-bit values; fps, bitrate and GOP must be positive.

    A side-by-side stereo video file can be shown with one half per eye:

    ```
    cargo run -p kitvr-server --release -- --source file:stereo.mp4 --width 3664 --height 1920 --stereo-sbs
    ```

    `--width` is the combined image width. For SteamVR capture, see the driver and Linux
    instructions below.

### Optional desktop app

Build the desktop GUI and server together so the server executable sits beside the app:

```
cargo build --release -p kitvr-desktop -p kitvr-server
```

Run `target/release/kitvr-desktop` (or `kitvr-desktop.exe` on Windows). Choose a source and
encoder, then start streaming; the GUI displays the PC address to enter in the Quest app and shows
server output. FFmpeg must be installed and available on `PATH` (or set `KITVR_FFMPEG`). The
existing `kitvr-server` command-line workflow remains available without the GUI. Stream choices are
saved between launches. On first launch, the app walks through PC setup, network requirements, and
connecting from the Quest; open **Tutorial** in the header to revisit it.
Open **Themes** to choose a preset or customize desktop background, panel, text, and accent colors.
The selection and custom colors are saved between launches; they do not change the Quest display.
Choose **SteamVR** to stream a side-by-side SteamVR capture; start SteamVR with the KitVR
capture layer or driver first. The captured image must actually contain both eyes.

Mouse control is opt-in: enable **hand/controller mouse** in the desktop app or pass
`--enable-mouse` to the server. Move your right hand or controller to move the pointer;
pinch or pull the trigger to left-click, and close your hand or squeeze the grip to right-click.
Linux requires a desktop portal with RemoteDesktop pointer support and its permission dialog.
Mouse control resets when tracking is lost or the client disconnects.
Connections require the Quest pairing key and use authenticated encryption. Keep the key private;
discovery metadata and network traffic timing and sizes remain visible.
The option is off at every desktop app launch.

### Desktop avatar

Choose **Choose avatar...** in KitVR Desktop to select a VRM 0.x or 1.0 file you have
permission to use, or select one from the mascot menu. You can also drop a file on the mascot.
If the mascot is already open, use its menu or close it before choosing from KitVR Desktop.
In the Quest launcher, **Immersive curved desktop** wraps the desktop stream onto a
world-anchored 180-degree screen when supported. The avatar remains part of the captured
desktop image, rather than a separate 3D object.
VRChat does not expose an avatar's model through OSC; an avatar available only
inside VRChat cannot be imported directly. If an avatar faces backward, choose **Reverse avatar
view** in its menu or launch `kitvr-mascot avatar.vrm --reverse-view`. Enable **Send tracking to
desktop avatar** before starting the server (or pass `--avatar-tracking`). The left stick moves the character along the
desktop; head and hand poses drive an approximate animation. On hardware that supplies body
tracking, valid hips, knees and ankles also drive the legs. Quest 2 has not reported full-body
tracking support. Tracking stops after packets time out.

Press the left controller's menu button to open the avatar's application list; use the left stick
to choose an application and X to launch it. You can also use the avatar's on-screen menu and,
with hand/controller mouse enabled, select applications with the pointer. Windows lists shortcuts
from the user's and shared Start Menu Programs folders; Store apps without shortcuts there are not
listed. Linux lists desktop entries outside Flatpak; it cannot launch host applications from Flatpak.
The avatar uses X11/XWayland on
Linux; desktop policies can prevent overlay positioning or click-through. This is a separate
desktop VRM character, not a direct rendering of the VRChat avatar. Tracking forwarded over
loopback can be read by local processes; enable avatar tracking only when those local processes
are trusted.

The desktop app checks GitHub Releases on startup and offers the latest platform package when it
finds a newer version. Choose **Get update** to download and apply it; the app stops its stream and
restarts after replacement. SteamVR is not updated by this mechanism.

GitHub Actions packages Windows as `KitVR-windows-x86_64.zip` (desktop and server executables
together) and Linux as `KitVR-linux-x86_64.AppImage`. Both packages still require FFmpeg installed
on the PC; the AppImage bundles the GUI and KitVR server, not FFmpeg or the GStreamer
tools and plugins required for Wayland capture.

SteamVR builds also publish a separate `KitVR-steamvr-driver-windows-x86_64.zip` or
`KitVR-steamvr-driver-linux-x86_64.tar.gz`. This experimental HMD driver registers the headset and
forwards Quest head/controller poses and basic controller input into SteamVR over loopback UDP
port 9945. Its controller visual defaults to SteamVR's Quest 2 model; the headset model is not
currently detected. On Windows it also captures SteamVR's composited frames for
`kitvr-server --source steamvr --stereo-sbs`; see [steamvr/README.md](steamvr/README.md).

Build the tracking prototype locally with CMake 3.22 or newer:

```
cmake -S steamvr -B steamvr/build
cmake --build steamvr/build --config Release
cmake --install steamvr/build --prefix steamvr/package
```

The OpenVR 2.15.6 driver header is fetched and checksum-verified at configure time. Register the
installed `steamvr/package/kitvr` directory with SteamVR's `vrpathreg adddriver` command. Remove it
with `vrpathreg removedriver` and the same path.

## Audio

PC audio plays in the headset, and the headset microphone can be sent back to the PC.
Devices are picked by a fragment of their name, so virtual devices work like any other.

```
kitvr-server --list-audio                      # show device names
kitvr-server --audio-device "<name>"           # what the headset hears (default: system output)
kitvr-server --mic-device "<name>"             # where the headset microphone goes (default: off)
kitvr-server --no-audio
```

The microphone is off by default because the only safe default target, your speakers, would
play your own voice back. The Quest asks for microphone permission the first time. If the
prompt never appears, grant it with
`adb shell pm grant com.crystalkitsune.kitvr android.permission.RECORD_AUDIO`.

### Using Voicemeeter (Windows)

Voicemeeter's virtual devices are ordinary Windows audio devices, so no special integration is
needed. Start Voicemeeter first, then run `kitvr-server --list-audio` to see the exact names on
your install (they vary by version, for example "Voicemeeter Out B1" or "VoiceMeeter Output").

- **Headset audio (PC to Quest).** Capture a virtual output bus: `--audio-device "Out B1"`
  (or B2 and so on, matching a name from the list). In Voicemeeter, switch on that bus (B1, B2...)
  for every strip you want to hear in the headset. This gives you the finished mix.
  KitVR records buses as recording devices and anything else in loopback mode.
- **Microphone (Quest to PC).** Send it to a virtual input: `--mic-device "Voicemeeter Input"`
  or an Aux input. Then in Voicemeeter route that strip to the bus your chat app uses, and set
  the app's microphone to that bus's output device.
- **Avoid feedback.** Do not route the microphone strip to the same bus you capture for the
  headset, or you will hear yourself.
- **Latency.** Voicemeeter adds its own buffering. Keep its driver buffer small, and expect the
  total to be higher than with a plain device.
- **Sample rate.** Any device rate is converted to 48 kHz by the server, so you do not need to
  match Voicemeeter's rate.

Voicemeeter only exists on Windows. This has not been tested with Voicemeeter yet.

### Audio on Linux

The Linux backend uses `pactl`, `parec` and `pacat` (package `pulseaudio-utils`, which works
with PipeWire). Inside the Distrobox container: `sudo apt install pulseaudio-utils`.
`--list-audio` shows sources and sinks. For a virtual microphone cable, create a null sink
(`pactl load-module module-null-sink sink_name=kitvr_mic`) and pass `--mic-device kitvr_mic`.
Apps then record from `kitvr_mic.monitor`.

## How the server works today

The server spawns ffmpeg to capture and encode, splits its HEVC output into frames, and sends
them with the KitVR packets. It works on both OSes with one code path. Known costs:

- About one extra frame of latency, because a frame is only known to be complete when the next begins.
- Keyframe requests cannot be honored. The stream uses a fixed GOP (`--gop`, default 60 frames),
  so recovery after packet loss takes up to one second.
- Mouse control is opt-in and requires pairing. Audio is raw PCM, not compressed.

Replacing the bridge with the native backends in `crates/server/src/platform/` removes these.

## Status

| Piece | State |
|---|---|
| Protocol: control, video, tracking | implemented in Rust and C++ |
| Server: ffmpeg bridge (Windows and Linux) | implemented; Wayland tested with Quest 2 |
| Server: native capture, encode, input | stubs |
| Quest client: OpenXR, MediaCodec, networking | implemented; tested on Quest 2 |
| Audio: PC to headset, and microphone to PC | implemented, untested on hardware |
| Controller and hand input | basic controller emulation and opt-in mouse control |
| SteamVR frames on Linux (Vulkan layer, virtual display) | streams the SteamVR compositor end to end; headset untested |
| SteamVR frames on Windows (driver virtual display) | implemented, untested on Windows |
| Authentication and encryption | protocol v2 pairing and encrypted control/media implemented; Quest 2 tracking and video verified live |

SteamVR streaming and body tracking remain experimental and depend on runtime and hardware support.

On Linux the SteamVR driver cannot receive frames at all, because SteamVR for Linux does not hand
them to drivers and only renders to a display it drives directly. KitVR's Vulkan layer gives
vrcompositor a virtual display and captures what it renders, and `kitvr-server --source steamvr`
streams the result. See [linux/README.md](linux/README.md).

## Next steps

1. Get the test pattern showing in the headset.
2. Desktop capture with a hardware encoder, then measure latency.
3. Native capture and encode backends (removes the bridge's limits).
4. Pairing and encrypted media.

## License

This project is licensed under the MIT License. See the [LICENSE](LICENSE) file for details.


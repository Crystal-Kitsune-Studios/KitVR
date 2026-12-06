# Quest Hub prototype

The Hub is marked WIP in the launcher and apartment. It is an experimental OpenXR apartment with primitive placeholders and an
optional local furniture pack. Pair and connect using
the existing launcher. During development **Boot straight to desktop** defaults on;
turn it off to try the Hub at startup. Point at an object with a controller or tracked hand and
pull the trigger or pinch. Move with the left controller thumbstick relative to
where you are looking; physical room-scale movement still works. Smooth movement
may cause discomfort; release the stick to stop. The layout has a rear workstation,
left scanner nook, central SATCHEL table, front sleeping area and entrance behind
the starting position. A short stair leads up to the rear workstation; the camera
and controller ray rise smoothly with the floor. The
TV opens the existing stream in a primitive theater
with a curved screen when the runtime supports it; the PC opens the desktop stream.
The scanner is a stub and reports that floating windows are unavailable. The SATCHEL
opens an in-Hub settings panel; its pairing action returns to the existing launcher.
The door starts passthrough when supported, otherwise it informs the user and
quits. Press right B, or pinch both hands, to return to the Hub from a stream,
settings or passthrough. The left menu button remains reserved for the desktop
application launcher.

The launcher persists **Boot straight to desktop**, the headset-local day/night
cycle, ambience mute, and ambience volume. These are also adjustable from the
SATCHEL panel and saved through the launcher's process. When the cycle is disabled
the view uses daylight. The optional looping audio slot is
`Android/data/com.crystalkitsune.kitvr/files/hub/ambient.mp3` on the headset
(or `ambient.ogg` if no MP3 is present): no audio file is distributed.
A missing file is logged and produces no audio.

## Architecture

`quest/app/src/main/cpp/hub/hub.{h,cpp}` contains the fixed-capacity interactable
registry, ray intersection, press-edge selection, and transition state.
`IHubInteractable` supplies an ID, label, bounds, hover/select callbacks, and an
`enter(ModeHost&)` callback. `ModeManager` drives the switch and fade;
`main.cpp` wires it to OpenXR inputs, the existing streaming session and the
Android activity. `hub/scene.cpp` renders per-eye placeholder geometry in local
space and uses the device's local clock for the procedural mountain window.
The scanner is intentionally behind `Scanner`; `ScannerStub` does not implement
body tracking or spatial windows.

For a new mode, add one `hub/modes/*.cpp` containing an `IHubInteractable`
implementation and a `Registrar`. Existing `Prop` can be used for a box with a
label and an `enter` callback. Optional `VisualPart` arrays describe colored
box or low-poly cylinder pieces relative to that box; the box remains the interaction target.
The build discovers mode files automatically.
Keep the object alive for the process lifetime, give it a unique ID, and define
its bounds in Hub local-space meters. Existing `ModeHost` actions can be used
directly; a mode requiring new platform functionality also needs an appropriate
host interface and implementation. The registry has a maximum of 32 entries.

## Art and audio

`hub/modes/*.cpp` identifies the TV, desktop, scanner, SATCHEL and door slots.
The floor, walls, couch, table and procedural window are drawn in `hub/scene.cpp`.
Replace these primitives with appropriately licensed, Quest-optimized models,
retaining interaction bounds or replacing them with matching collision geometry.
Use baked or simple lighting, avoid allocations in frame loops, and profile with
video decoding active on Quest 2. Add the optional ambient file locally at the path
above; do not commit it without explicit asset permission.

For the optional furniture prototype, download the following CC0 1.0 GLB files
from [3DAssets.dev's Cyberpunk Apartment and Neon Block pack](https://3dassets.dev/packs/cyberpunk-apartment-and-neon-block)
into a directory **outside the repository**, using the filenames shown:

| File | Source |
| --- | --- |
| `desk.glb` | https://cdn.3dassets.dev/assets/37809/v1/model.glb |
| `sofa.glb` | https://cdn.3dassets.dev/assets/37806/v1/model.glb |
| `table.glb` | https://cdn.3dassets.dev/assets/37807/v1/model.glb |
| `chair.glb` | https://cdn.3dassets.dev/assets/37808/v1/model.glb |
| `rack.glb` | https://cdn.3dassets.dev/assets/37822/v1/model.glb |
| `door.glb` | https://cdn.3dassets.dev/assets/37788/v1/model.glb |
| `holo.glb` | https://cdn.3dassets.dev/assets/37811/v1/model.glb |

Run `python3 quest/tools/build_hub_art.py /path/to/models /path/to/apartment.kvm`,
then copy the result to `Android/data/com.crystalkitsune.kitvr/files/hub/apartment.kvm`
on the headset and restart KitVR. The converter checks pinned hashes and bakes
static transforms, material colors and simple lighting. The approximately 19,000-triangle
result is loaded once and drawn in one call per eye. These third-party models are
not distributed with KitVR; missing or invalid art falls back to placeholders
with a log message. They are temporary furnishings, not a reconstruction of the
reference art.

## Limitations and TODOs

- The scene, hand/controller aiming, stair comfort, and frame budget need live Quest 2
  verification. Controller locomotion has approximate collision for major furniture
  and partitions; room-scale physical movement cannot be blocked by virtual walls.
  Hand-only locomotion is not implemented.
- The scanner and floating-window interaction are not implemented. Provide real
  tracked spatial-window behavior behind the scanner interface.
- SATCHEL's pairing action opens the 2D launcher; pairing still precedes entering
  the Hub. Remote stream settings are currently configured on the host.
- Bitrate, resolution and refresh rate cannot yet be changed from the headset:
  the host's FFmpeg bridge ignores bitrate requests and is configured at startup.
  Implement authenticated validation, explicit acknowledgements, safe encoder
  restart/reconfiguration, and Linux/Windows tests before enabling these controls.
- The theater reuses the current capture and composition path and primitive
  geometry. Stereo streams continue to use their existing stereo presentation.
  Fade behavior and the screen's placement need device validation.
- Passthrough capability detection, lifecycle, fallback, and both input paths
  need live-device validation.
- The Hub stops its media decoder and requests a fresh control connection when
  leaving a stream; the host starts sending only after tracking resumes. Verify
  reconnect latency, transition stutter, and the Quest 2 frame budget on device.

The existing capture path is unchanged. Protected content remains subject to
the operating system's and source application's restrictions; do not bypass DRM
or implement capture workarounds.

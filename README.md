# Trails of Cold Steel IV — Character Face HBAO+ & MSAA Ground Fix

A lightweight, zero-dependency DirectX 11 proxy mod (`dxgi.dll`) for **The Legend of Heroes: Trails of Cold Steel IV** (PC) that fixes two major rendering issues in the PC port — plus includes an optional mouse camera fix:

1. **Character Face HBAO+ Fix (`[HBAOFaceFix]`, ON by default)** — Eliminates **HBAO+** dark smudging and blotches on character faces, mouths, eyes, and skin while keeping **100% of HBAO+ ambient occlusion** intact on hair, hats, glasses, clothing, armor, monsters, and the entire world.
2. **MSAA Grazing-Angle Ground Band & PostFX Depth Fix (`[MsaaGroundFix]`, ON by default)** — Completely eliminates the sweeping dark, shadow-like bands that appear across terrain at low/grazing camera angles when **MSAA (`2x/4x/8x`)** is enabled, and fixes a `(+1, +1)` pixel depth-sampling misalignment across all 57 `MSAA_DEPTH` PostFX shaders.
3. **Optional Mouse Camera Fix (`[MouseCameraFix]`, OFF by default)** — Eliminates the analog-stick deadzone, frametime smoothing jitter, horizontal coasting inertia, and orbit follow-spring lag on mouse camera look without affecting gamepads, cutscenes, or walking follow.

---

## The Problems

### 1. HBAO+ Face Smudging
Enabling **HBAO+** in *Trails of Cold Steel IV* adds rich contact shadows to environments and character outfits, but NVIDIA's screen-space horizon-based ambient occlusion treats the subtle 3D geometry of anime-styled noses, eye sockets, mouths, and chins like realistic creases. At certain camera angles and lighting conditions, this produces dark, muddy shadows ("smudged faces") across characters' skin.

<!-- Optional: Add before/after screenshots to your repo (e.g. in a screenshots/ folder) and uncomment below:
| Vanilla HBAO+ (Smudged Face) | With Face HBAO+ Fix (Clean Face, Full Scene HBAO+) |
| :---: | :---: |
| ![Before HBAO](screenshots/hbao_before.png) | ![After HBAO](screenshots/hbao_after.png) |
-->

### 2. MSAA Grazing-Angle Dark Ground Bands
With **MSAA** enabled (`2x`, `4x`, or `8x`), tilting the camera to a low angle causes dark, shadow-like sweeping bands to appear across the ground and move forward with your character. Disabling MSAA removes them, while disabling HBAO+ or shadows has no effect.

This is caused by a porting bug in CS4 PC's `postfx.fx` `MSAA_DEPTH` helper: 57 out of 58 `Texture2DMS` PostFX shaders sample hardware depth with `DepthBuffer.Load(int2(uv * dim + 0.5), 0)`. Because `uv` on fullscreen quads is already at pixel center `(x + 0.5, y + 0.5)`, adding `+ 0.5` shifts every MSAA depth read by `(+1, +1)` pixels (closer on terrain) and reads only sample 0. In the glare/godray depth-occlusion pass (`DXBC #110`), comparing that shifted depth against unshifted MRT2 depth (`FocusBuffer`) falsely triggers `hwZ < mrtZ` on grazing-angle terrain slopes, punching sharp dark cutouts out of the glare/godray pass.

<!-- Optional: Add before/after screenshots to your repo (e.g. in a screenshots/ folder) and uncomment below:
| Vanilla 8x MSAA (Dark Ground Bands) | With MSAA Ground Fix (Full 8x MSAA, Zero Bands) |
| :---: | :---: |
| ![Before MSAA](screenshots/msaa_before.png) | ![After MSAA](screenshots/msaa_after.png) |
-->

Previously, the only workarounds were disabling **HBAO+** or turning **MSAA** off globally. **This mod fixes both surgically so you can keep HBAO+ and 8x MSAA enabled everywhere.**

---

## Features

- **Zero Game File Modifications** — Pure drop-in `dxgi.dll` proxy; does not modify `ed8_4_PC.exe`, `GFSDK_SSAO_D3D11.win64.dll`, or any `.pka` game archives.
- **Skin & Face HBAO+ Precision** — Audited across all 11,372 asset packages in CS4:
  - Cleanses faces, mouths, eyeballs, and exposed non-normal-mapped skin on all playable characters and NPCs (including asset edge cases such as Ennea, Theresia, Olivier, and Demon McBurn).
  - Leaves **100% of HBAO+** untouched on clothing, ribbons, metallic trims, armor, monsters, props, and world geometry.
  - Preserves natural HBAO+ shading from foreground hair bangs, hats, and glasses frames overlapping the face.
- **Complete MSAA PostFX Depth Fix** — Fixes all 57 affected `MSAA_DEPTH` pixel shaders in `postfx.fx.phyre`:
  - Eliminates grazing-angle dark ground bands across `2x`, `4x`, and `8x MSAA` (and TSSAA) at any resolution or aspect ratio while preserving genuine foreground glare occlusion.
  - Restores exact 1:1 pixel alignment between depth and color in HBAO+ distance fade, godrays, Depth of Field, SSR, and motion blur.
  - Automatically dormant when MSAA is disabled.
- **Optional Smooth Mouse Camera (`F8`)** — Disabled by default; removes mouse deadzone drops (`<= 1.2` counts/frame), high-refresh frametime jitter (`120–240 Hz`), horizontal coasting inertia, and orbit spring lag while keeping gamepad controls and walking follow 100% vanilla.
- **Negligible Performance Impact** — ~`0.02–0.05 ms` for the Face HBAO+ cleanse pass (only when characters are on screen) and ~`0.01 ms` / zero overhead for the MSAA PostFX fixes.
- **Live In-Game Hotkeys** — Toggle every fix ON/OFF independently in real time (`F10`, `F9`, `F8`) or hot-reload `hbao_face_fix.ini` (`F11`) without restarting.

---

## Installation

1. Download the latest release (or grab `dxgi.dll` and `hbao_face_fix.ini` from this repository).
2. Copy **`dxgi.dll`** and **`hbao_face_fix.ini`** into your *Trails of Cold Steel IV* `bin\Win64` folder (next to `ed8_4_PC.exe`):
   ```text
   <Game Folder>\bin\Win64\
   ├── ed8_4_PC.exe
   ├── dxgi.dll            <-- place here
   └── hbao_face_fix.ini   <-- place here
   ```
   *(Default Steam path: `C:\Program Files (x86)\Steam\steamapps\common\The Legend of Heroes Trails of Cold Steel IV\bin\Win64\`)*
3. Set **SSAO** to **HBAO+** and **Anti-Aliasing** to your preferred **MSAA** level (`2x`/`4x`/`8x`) in the game launcher, then launch normally.

### Using Alongside Another `dxgi.dll` Mod (ReShade / VR Mod)
- **ReShade:** Install ReShade as `d3d11.dll` (or rename ReShade's DLL to `d3d11.dll`) so both load side by side.
- **Chained `dxgi.dll` Loaders:** If you use a proxy loader (such as a VR mod `dxgi.dll`) that chains to `hbao_face_fix.dll`, simply rename this mod's `dxgi.dll` to `hbao_face_fix.dll` and place it next to `hbao_face_fix.ini` in `bin\Win64\`.

### Uninstallation
Simply delete `dxgi.dll` (or `hbao_face_fix.dll`), `hbao_face_fix.ini`, and (if generated) `hbao_face_fix.log` from `bin\Win64\`.

---

## In-Game Hotkeys

| Default Key | Action | Audio Cue |
| :---: | :--- | :--- |
| **`F10`** | Toggle **Face HBAO+ Fix** ON / OFF live | High = ON, Low = OFF |
| **`F9`** | Toggle **MSAA Ground Fix** ON / OFF live | High = ON, Low = OFF |
| **`F8`** | Toggle **Mouse Camera Fix** ON / OFF live | High = ON, Low = OFF |
| **`F11`** | Reload **`hbao_face_fix.ini`** live without restarting | Mid tone |

*(All hotkeys and audio cues can be customized or disabled in `hbao_face_fix.ini`.)*

---

## Configuration (`hbao_face_fix.ini`)

All settings are optional and pre-tuned out of the box:

```ini
[HBAOFaceFix]
; Enable or disable the character face HBAO+ smudge fix (1 = ON, 0 = OFF)
Enabled=1

; Strength of HBAO+ removal on character faces, mouths, and eyes
;   1.0 = completely clean anime faces (recommended)
;   0.85 = remove 85% of face HBAO while keeping 15% subtle shading
;   0.0 = vanilla HBAO+
MaskStrength=1.0

; Hardware depth match tolerance for 8x MSAA / 1x depth comparison
DepthEpsilon=0.000004

; Optional depth-gated seam dilation in pixels (0 = exact MSAA subpixel mask, 1 = 1px seam guard)
EdgeDilatePixels=0
DilateDepthEpsilon=0.00012

; Include character eyeballs / sclera (1 = ON, 0 = OFF)
MaskEyes=1

; Include character mouth / lips / teeth submeshes (1 = ON, 0 = OFF)
MaskFaceParts=1

[MsaaGroundFix]
; Fix MSAA grazing-angle dark ground bands caused by CS4 PC postfx.fx's MSAA_DEPTH (+0.5, +0.5)
; pixel-shift bug and single-sample depth comparison in Texture2DMS PostFX passes (1 = ON, 0 = OFF)
; Press F9 in-game at any time to toggle ON/OFF live while keeping MSAA enabled!
Enabled=1

; Also fix the (+0.5, +0.5) MSAA_DEPTH pixel-shift bug in all other PostFX MSAA depth passes
; (HBAO+ distance fade, Godrays, Depth of Field, SSR, and Motion Blur; 1 = ON, 0 = OFF)
FixAllPostFxMsaaDepth=1

[MouseCameraFix]
; Fix slow/draggy mouse camera, deadzone, frametime jitter, and post-stop drift (0 = OFF / vanilla default, 1 = ON)
;   - Eliminates the 0.1f gamepad stick deadzone (<= 1.2 counts/frame) on mouse camera look
;   - Cancels CS4's 0x1E48DD dt/smoothedFrameTime jitter so 1 mouse count = exact constant angle at any FPS (incl. 240Hz)
;   - Removes gamepad horizontal coasting/inertia lag (RemoveInertia=1)
;   - Replaces 0x1E9350 slow follow-spring on mouse orbit with smooth spherical zero-drift tracking (RemoveSmoothing=1)
;     while keeping character walking follow, camera reset, cutscenes, and gamepad 100% smooth vanilla
Enabled=0

; Remove horizontal mouse velocity coasting after stopping (1 = ON, 0 = OFF)
RemoveInertia=1

; Replace slow vanilla follow-spring on mouse orbit rotation (1 = ON, 0 = vanilla spring)
RemoveSmoothing=1

; Orbit micro-smoothing time constant in milliseconds (only when RemoveSmoothing=1):
;   10.0 = recommended for 120-240Hz (butter-smooths discrete mouse counts across frames, settles in ~30ms w/ zero drift)
;    0.0 = raw 0ms instant lock (zero lag, no smoothing)
;   15-20 = extra silky panning (edit and press F11 in-game to test live!)
RotationSmoothMs=10.0

; Independent mouse sensitivity multipliers on top of in-game MouseSensitivity & Camera Speed
; (Edit and press F11 in-game to tune live without restarting)
YawScale=2.5
PitchScale=2.0

[Hotkeys]
; Virtual-Key codes in hex or decimal (0x77 = F8, 0x78 = F9, 0x79 = F10, 0x7A = F11; set to 0 to disable)
; Press F10 in-game at any time to toggle the Face HBAO+ Fix ON/OFF live!
ToggleKey=0x79

; Press F9 in-game at any time to toggle the MSAA Ground Fix ON/OFF live!
MsaaGroundToggleKey=0x78

; Press F8 in-game at any time to toggle the Mouse Camera Fix ON/OFF live!
MouseCamToggleKey=0x77

; Press F11 in-game to reload changes made to hbao_face_fix.ini without restarting
ReloadIniKey=0x7A

; Play a brief soft tone when pressing F8/F9/F10/F11 (1 = ON, 0 = OFF)
ToggleBeep=1

[Debug]
; Write startup & detection diagnostics to hbao_face_fix.log (1 = ON, 0 = OFF)
Logging=1

; Debug view: render detected character face mask as solid black AO (0 = OFF, 1 = ON)
VisualizeMask=0
```

---

## Compatibility

- **Game Versions**: Compatible with Steam and GOG DirectX 11 builds (`bin\Win64\ed8_4_PC.exe`). The Face HBAO+ Fix and MSAA Ground Fix rely solely on D3D11 shader/texture reflection and work across builds; the optional Mouse Camera Fix verifies exact call-site bytes before patching and skips safely if an unrecognized binary is detected.
- **SenPatcher**: Fully compatible (SenPatcher uses `dinput8.dll`, whereas this mod uses `dxgi.dll`).
- **Resolution & MSAA**: Tested at `1080p`, `1440p`, `4K`, Ultrawide, and `1x/2x/4x/8x MSAA` + TSSAA.

---

## How It Works (Technical Overview)

1. **Loader-Lock-Safe DXGI Proxy & Persistent Context Hooking**
   - Forwards all 20 Windows 10/11 `dxgi.dll` exports dynamically to `System32\dxgi.dll` via `InitOnceExecuteOnce`.
   - Installs a persistent 256-slot shadow `ID3D11DeviceContext` vtable that forwards dynamically through the driver's mutable dispatch table — remaining active across NVIDIA `nvwgf2umx.dll` amortized command-list fast-path swaps — and hooks `GFSDK_SSAO_Context_D3D11::RenderAO`.
2. **Character Face HBAO+ Cleanse Pass**
   - Parses `DXBC` -> `RDEF` reflection metadata on `CreatePixelShader` to locate `CartoonMapSampler`, `SphereMapSampler`, `NormalMapSampler`, `CubeMapSampler`, and `DiffuseMapSampler` register bindings across PhyreEngine's `ed8_chr.fx` permutations.
   - Identifies character skin toon ramps (`dlight_skin`), eyeball sphere maps (`eyes_sphere` / `chr195_eyes2`), and `dlight_conv` face diffuse pairs (Ennea `chr039_00`, Theresia `chr737_00`) via Mip-0 FNV-1a hashes on `CreateTexture2D`, while rejecting normal-mapped/cube-mapped draws, depth-only shadow/fade passes, and back-face toon outlines.
   - Replays qualifying opaque character face/eye/skin draws into a matching `Texture2D` / `Texture2DMS` `FaceDepth` buffer, then runs a per-sample fullscreen cleanse pass onto `SSAOBuffer` immediately after `GFSDK_SSAO::RenderAO` so foreground hair, hats, and glasses retain 100% of their HBAO+ shading down to the subpixel edge.
3. **MSAA Grazing-Angle Ground Band & PostFX Depth Fix**
   - **Part A (Glare/Godray Depth-Occlusion Shader, `DXBC #110`)**: Detected on `CreatePixelShader` via its exact signature (`ColorBuffer`, `GlareBuffer`, `FilterTexture`, `FocusBuffer`, `Texture2DMS`, `LD_MS`, and `1/256` MRT2 unpack constant `0x3B800000`). Paired with a compiled `ps_5_0` replacement shader that removes the `(+0.5, +0.5)` shift via `floor(duv * dim)` and evaluates `max` across all MSAA depth samples (`0..N-1`), eliminating false `hwZ < mrtZ` cutouts on every slope and MSAA level while preserving genuine foreground non-MRT depth occlusion.
   - **Part B (All 56 Other `postfx.fx` `MSAA_DEPTH` Shaders)**: Scans `SHEX`/`SHDR` bytecode in `Texture2DMS` pixel shaders for `MAD` instructions with 4-component immediate `l(0.5, 0.5, 0.0, 0.0)` followed within 6 instructions by `FTOI` + `LD_MS`, patches the constant to `l(0.0, 0.0, 0.0, 0.0)`, and recalculates the DXBC MD5 digest.
   - Swaps original vs. fixed shaders instantaneously inside `PSSetShader` so pressing `F9` toggles cleanly with zero stutter.
4. **Optional Mouse Camera Fix**
   - Installs byte-verified relative call-site hooks on `ed8_4_PC.exe`'s field/battle camera stick-input, speed-lerp, and smooth-follow calls via a ±2 GB near-allocated relay page (`Enabled=0` by default).

---

## Building from Source

No Visual Studio installation or external SDKs are required. Using [Zig](https://ziglang.org/download/) (`0.14+`) on Windows:

```powershell
zig c++ -shared -O2 -Wall -Wno-unused-function -std=c++17 src\dxgi_hbao_fix.cpp src\dxgi.def -o dxgi.dll -luser32 -lkernel32 -lgdi32 -ld3d11 -ldxgi
```

### Repository Structure

```text
├── dxgi.dll                # Prebuilt 64-bit drop-in proxy DLL
├── hbao_face_fix.ini       # Configuration & live hotkey settings
├── README.md               # Documentation
└── src/
    ├── dxgi_hbao_fix.cpp   # Full C++17 / D3D11 / HLSL source
    └── dxgi.def            # Win64 DXGI export definition table
```

---

## License

Released under the [MIT License](https://opensource.org/licenses/MIT).

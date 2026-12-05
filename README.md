# Crimson Desert VR (CDVR)

A VR mod for **Crimson Desert** (Pearl Abyss, Steam, D3D12). The game is rendered in **true native stereo**: each eye
is drawn by the game from its own camera position in the same game tick. It is not alternate-eye rendering (AER) and
not a depth reprojection. DLSS keeps working, with a per-eye ghosting fix.

Version **1.3.5**.

## New in 1.3

- **First person is built into the mod** - nothing else to install. As the game loads its player camera presets, the
  mod gives every gameplay preset (every character; on foot, combat, aim, parry / lock-on, riding, gliding, swimming,
  climbing) a first-person zoom level on the face with the head mesh cut away - in memory, the game files are never
  touched. End switches it; with First person on at start, the game starts in it.

## New in 1.2.1

- First person on **TrueFirstPerson** (face bone, head mesh cut, body-locked) - see the packs in the zip; reliable
  zoom switching; stereo reconstruction **without DLSS / FSR**; **Decoupled pitch**; panel pointer no longer drifts.

## New in 1.2

- **Head steering** (Camera tab): the character turns to where you look - in **first person** (always) and / or in
  **combat** (a few seconds after each attack input), so you direct the sword, the spells and the bow with your head.
  Your mouse / right stick still turn the camera. Optional, both off by default.
- **Panel restyle**: semi-transparent black, gold frame and accents, gold tabs glowing cyan.
- **First person**: eye offsets fixed (Z was backwards) and independent of looking up / down; parry lock-on against
  large enemies and the bow dodge-shot stay in the head.
- **Stereo reconstruction fixed** (it could never engage in 1.1.0 - see the changelog).
- **Game updates**: fallback signatures, offsets read from the game's own code, data-layout checks, and a compatibility
  report (Advanced -> Game version check). A hook a game update breaks switches off only its own feature.

## New in 1.1

- **Stereo reconstruction** (VR mode *Recon*): removed in 1.3.5.

## Features

- **Native stereo**: two game frames per VR frame. The game clock is held for the right eye, so cloth, wind, particles
  and animation sit at the same moment in both eyes.
- **Fast Stereo Reconstruction** (VR mode "Fast", 1.4): one eye drawn per game frame, the other rebuilt from that
  picture and its depth (and its own last frame behind close objects) - about twice Native's frame rate, with slight
  depth errors possible on reflections, fog and particles. Needs DLSS or FSR.
- **Clean DLSS in stereo**: a separate DLSS history, previous camera and motion vectors for each eye, and the same
  jitter in both eyes. Removes the halo around characters and the one-eye noise.
- **Foveated DLSS**: DLSS on the centre of each eye only, with a light TAA on the periphery. Big performance gain.
- **Foveated rendering** (variable rate shading, tier 2).
- **DLSS model selection** (Default / K / M / L / J).
- **Head aim**: while the bow crosshair is shown (or while Q / LT is held, or always), the game camera follows your
  head, so arrows go where you look. The HUD locks to your view while aiming.
- **HUD on its own panel** (world- or head-anchored); the minimap, quest text and wheel menus stay readable.
- **Cutscenes in full-view VR**: the cinematic black bars are removed and you can look around; cutscene cameras get
  head tracking and correct stereo.
- **Characters kept at the edge of view**: NPCs and animals are no longer culled at the edge of a wide headset view.
- **Game patches**: depth of field off, motion blur kept off, cutscene / photo-mode vignette, film grain and chromatic
  aberration off, 30 fps cutscene cap removed.
- **In-headset settings menu** (Insert key, or hold L3 + R3), live changes, saved to `cdvr_config.txt`.
- **Built to survive game updates**: every engine hook is found by signature at start-up, and function starts come from
  the exe's own unwind table. The log names any piece that was not found.

## Requirements

- Crimson Desert (Steam), DirectX 12.
- An OpenXR headset runtime (SteamVR, Oculus / Meta, WMR, Virtual Desktop, ...).
- An NVIDIA RTX GPU is recommended (DLSS). A fast GPU is needed: native stereo renders the game twice per VR frame.

## Installation

1. Download the release zip.
2. Copy `dxgi.dll` and `openxr_loader.dll` into the game's `bin64` folder, next to `CrimsonDesert.exe`
   (`...\steamapps\common\Crimson Desert\bin64`).
3. First person is built in: press End in game (or switch it on in the VR panel's Camera tab). Remove any first-person
   camera-preset mod you installed for 1.1 / 1.2 (the built-in one leaves an installed one's head levels alone).
4. Start your VR runtime, then start the game from Steam.
5. (Stereo reconstruction was removed in 1.3.5.)

On first start the mod writes `cdvr_config.txt` (all settings, with comments) and `cdvr.log` next to the exe.

To uninstall, delete `dxgi.dll`, `openxr_loader.dll`, `cdvr_config.txt` and `cdvr.log` from `bin64`.

After a game update the first start is slow while the game recompiles its shaders.

**Game updates.** The mod has no fixed addresses: every engine hook is found by its code signature at start-up (with
fallbacks), so most game updates need nothing. Check the VR panel's Advanced -> Game version check line (or the
`compat:` lines in `cdvr.log`); a hook that is not found only switches its own feature off. If a game update changes the
camera presets, the built-in first person rewrites the new presets the same way (it works on the preset text, not on
fixed offsets); the log line "First person (built in): camera preset file ..." shows what it did.

## Controls

Defaults - change or add any of them on the VR panel's **Hotkeys** tab.

| Action | Key / button |
| --- | --- |
| VR panel | Insert, or hold L3 + R3 |
| Recenter | F9 |
| First person on / off | End |
| Cycle VR mode (Native, Fast, Mono, Flat) | F8 |
| HUD panel on / off | F7 |
| Flat screen on / off | F6 |
| Screenshot (PNG) | Delete |
| Head aim (Q / LT mode) | Q on the keyboard or LT on the pad |
| Head steering in first person / in combat | unbound (Hotkeys tab) |

In the panel: A / Enter change, Y / Home back to the default, LB / RB tabs, B / Backspace close; or the mouse.
1.0 recentered on F8: that key cycles the VR mode now (GOTGVR's layout); recenter is F9.

## Settings

Everything is in the in-headset menu and in `cdvr_config.txt`. The main ones:

| Setting | Default | What it does |
| --- | --- | --- |
| VR mode | Native | Flat (virtual screen), Mono (head-tracked, same image in both eyes), Native (two game views), Fast Stereo Reconstruction (one eye drawn per frame, the other rebuilt from depth: about twice the frame rate; needs DLSS or FSR) |
| First person | Off | The camera in the character's head (End) |
| First person eye Z (forward) | 0.35 m | How far forward of the face bone your eyes sit in first person (FpEyeForward) |
| Camera X / Y / Z | 0 | Third-person camera offsets (metres) |
| Frame limiter | 0 (off) | Game frames per second cap |
| Render resolution | 1.0 | Per-eye resolution relative to the headset's recommended size |
| Foveated DLSS / centre size | On / 0.50 | DLSS only on the centre of each eye |
| Foveated rendering | On | Coarser shading towards the edges (VRS) |
| DLSS model | Default | The game's / driver's choice, or a fixed transformer / CNN model |
| Head aim / active when | On / Bow crosshair shown | When the game camera follows your head for aiming |
| Head steering in first person / in combat | Off / Off | The character, weapon and walking direction turn to where you look |
| Steering input | Auto | Pad right stick or mouse motion (Auto: the device you used last) |
| Characters at the edge of view | Kept across the headset view | Stops NPCs vanishing at the edge of your view |
| Cutscenes without black bars | On | Fills the cinematic bars with the scene |
| HUD on its own panel, HUD anchor | On, World | HUD panel in the room, or following your view |

The **Effects** page lists the game's own rendering feature switches (live).

## Known issues

- Native stereo costs about twice the GPU time of the flat game. Use foveated DLSS and the DLSS mode (in the game's
  graphics settings) to get a stable frame rate.
- The game sometimes refuses to start in Steam offline mode after an update ("Verify your network connection"); go
  online once, start the game, then you can go back offline.
- Cutscene cameras that sit very close to your character can occasionally be taken for the gameplay camera for a moment.

## Building from source

See [docs/BUILDING.md](docs/BUILDING.md). Technical notes on how the mod hooks the engine are in
[docs/TECHNICAL_NOTES.md](docs/TECHNICAL_NOTES.md).

## Third-party code

- [MinHook](third_party/minhook/LICENSE.txt) (BSD 2-clause)
- [Dear ImGui](vrkit/third_party/imgui/LICENSE.txt) (MIT)
- [OpenXR SDK](third_party/openxr/LICENSE) (Apache 2.0) - headers and `openxr_loader.dll`
- [DirectX-Headers](third_party/directx-headers/LICENSE) (MIT) - D3D12 headers for the mingw build
- Fonts (SIL Open Font License 1.1, [third_party/fonts](third_party/fonts)): Cinzel, Marcellus, Spectral

## Credits (1.1)

- **mark-mon** - the VR framework GOTGVR is built on: the vrkit panel (tabs, hotkeys, mouse), the stereo
  reconstruction method this mode follows, the screenshot writer.
- **TrueFirstPerson** (timpadge) and **"Realistic First-Person Camera (No Auto-Zoom)"** for Crimson Desert - the
  first-person camera preset rules the built-in first person follows (face / head bone, head mesh cut, no look-ahead).
- RenderDoc in-application API header (MIT), development use only

Crimson Desert is a trademark of Pearl Abyss. This project is not affiliated with or endorsed by Pearl Abyss.

# Crimson Desert VR (CDVR)

A VR mod for **Crimson Desert** (Pearl Abyss, Steam, D3D12). The game is rendered in **true native stereo**: each eye
is drawn by the game from its own camera position in the same game tick. It is not alternate-eye rendering (AER) and
not a depth reprojection. DLSS keeps working, with a per-eye ghosting fix.

Version **1.0rc1** (release candidate).

## Features

- **Native stereo**: two game frames per VR frame. The game clock is held for the right eye, so cloth, wind, particles
  and animation sit at the same moment in both eyes.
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
3. Start your VR runtime, then start the game from Steam.

On first start the mod writes `cdvr_config.txt` (all settings, with comments) and `cdvr.log` next to the exe.

To uninstall, delete `dxgi.dll`, `openxr_loader.dll`, `cdvr_config.txt` and `cdvr.log` from `bin64`.

After a game update the first start is slow while the game recompiles its shaders.

## Controls

| Action | Key / button |
| --- | --- |
| Settings menu | Insert, or hold L3 + R3 |
| Recenter | F8 |
| Head aim (Q / LT mode) | Q on the keyboard or LT on the pad |

## Settings

Everything is in the in-headset menu and in `cdvr_config.txt`. The main ones:

| Setting | Default | What it does |
| --- | --- | --- |
| VR mode | Native | Flat (virtual screen), Mono (head-tracked, same image in both eyes), Native (full stereo) |
| Render resolution | 1.0 | Per-eye resolution relative to the headset's recommended size |
| Foveated DLSS / centre size | On / 0.50 | DLSS only on the centre of each eye |
| Foveated rendering | On | Coarser shading towards the edges (VRS) |
| DLSS model | Default | The game's / driver's choice, or a fixed transformer / CNN model |
| Head aim / active when | On / Bow crosshair shown | When the game camera follows your head for aiming |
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
- RenderDoc in-application API header (MIT), development use only

Crimson Desert is a trademark of Pearl Abyss. This project is not affiliated with or endorsed by Pearl Abyss.

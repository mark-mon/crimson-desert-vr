# CDVR technical notes

How the mod hooks Crimson Desert's BlackSpace engine (D3D12). Addresses are examples from the game builds the mod was
developed on; the mod finds everything by signature at start-up and logs what it found.

## Finding code across game updates

- Every engine hook is located by a byte signature on the function **body** (unique in the exe), never by a fixed
  address.
- The start of the function that contains a match comes from the exe's exception directory (x64 unwind data,
  `RtlLookupFunctionEntry`, chained entries followed back to the primary one) - `camhook::FuncStart`. A fallback scans
  back for int3 padding before a 16-byte aligned address. This survives updates that change prologues or the distance
  from the signature to the function start (the November 2026 update did exactly that to the frame timer).
- Stack frame sizes and other values the compiler may change are wildcarded in signatures.
- `cdvr.log` lists every hook with its address, or says which one was not found.

## Native stereo

- **Scene frame** (`stereo_render.cpp`): the game's per-frame scene function. In Native mode game frames alternate
  left / right; each VR frame is a pair.
- **Clock hold**: the frame timer function is hooked; on the right-eye frame the timer fields are restored so game time
  does not advance between the eyes (cloth, wind, particles and animation match). The held frame's measured time is
  carried into the next left frame, so the game runs at full speed.
- **CameraSync**: the right-eye frame gets the left frame's game camera, so the camera cannot turn between the eyes.
- **Per-eye offset**: the eye offset goes into the game's camera node (CameraApply hook) as well as the render view,
  because terrain and other node-placed geometry are positioned from the node.
- Frame pairing statistics are logged every 900 frames ("Native stereo: ... eyes filled ...").

## Camera

- **View getter** (`camhook.cpp`): the function that builds view / projection for a scene. Only the call that renders
  the main view follows the head. The projection is replaced by the headset's (per-eye asymmetric frustum).
- **CameraApply**: the camera controller's final state is applied to the camera node. The head pose is written into the
  state for that call (HeadInCamera), so aiming, interaction and culling follow the head.
- **Scripted cameras**: when the rendered camera is not the gameplay node (same sector, < 0.5 m and < 2 deg), the head
  is applied in the render view instead, and the eye offset is added on the other reads of the scripted camera's
  position (cutscene stereo fix). Optional: head and eye written into each camera of the getter's blend stack.
- **Character culling**: characters are culled with the camera node's FOV (CameraApply clamps the controller's FOV and
  passes it to the node). The mod raises that value, for the CameraApply call only, to the headset's widest field of
  view + 10 deg. The render projection is unchanged, so LOD does not change.

## DLSS (Streamline)

- `sl.interposer` imports are wrapped (`sl_hooks.cpp`). Each eye gets its own DLSS viewport (separate history), its own
  previous camera (clip-to-previous-clip), motion vectors rebuilt for the eye offset (`mvfix`, warp rebuild), and the
  same jitter in both eyes (JitterSync).
- Foveated DLSS (`fovdlss.cpp`): DLSS evaluates a centre crop of each eye; the periphery is the render image with a
  light TAA.
- Dynamic resolution is pinned (resolution changes in flight have been linked to driver crashes in VR).

## HUD

- The UI renderer's binds of the swap-chain buffer after the scene output pass are redirected to the mod's HUD texture,
  including binds with several render targets (swap-chain buffer + mask), which the minimap / quest group uses.
- The HUD texture is shown on an OpenXR quad layer (world- or head-anchored); while aiming it is centred on the aim ray.
- UI letterbox bars are keyed out of the HUD image. Full-screen fades hide the panel.
- A full-screen dark mask with clear edge rows is only treated as a pre-rendered movie while a scripted camera is
  active; the d-pad wheel menus draw the same pattern over gameplay.

## Cinematic letterbox

- In cinematics the engine limits the 3D scene to a 2.35:1 band computed from the render aspect (in a square VR eye
  that is about 29 % black at the top and the bottom).
- One global byte switches the whole feature: the `ClearLetterBoxDepth` pass checks it first, and the view constant
  builder reads it. `letterbox.cpp` finds the pass by signature, reads the byte's address from its first instruction
  and keeps it 0 while "Cutscenes without black bars" is on.

## Head aim

- Aiming is detected from the bow's crosshair in the HUD image (centre patch read back), or from Q / LT, or always on.
- While aiming, the HUD locks to the view and moves out to `HudAimDistance` so the crosshair sits near the target depth.

## Render size

- The game window is resized to the per-eye render size (headset recommendation x RenderScale); the desktop view is a
  crop. The game's swap chain is resized with it.

## Game patches

- Depth of field, cinematic effects, the cutscene 30 fps cap and motion blur are handled in `patches.cpp`,
  `cinematic.cpp` and `motion_blur.cpp`. The Effects menu page exposes the engine's 96 rendering feature switches
  (`render_features.cpp`).

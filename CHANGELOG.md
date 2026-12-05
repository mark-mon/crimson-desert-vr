# Changelog

## 1.4.0

- **New VR mode: Fast Stereo Reconstruction** (`VRMode = Fast`; panel View tab; F8 cycles Native -> Fast -> Mono ->
  Flat). The game draws ONE eye per frame, alternating, with the game clock running every frame; the other eye is
  rebuilt in the same frame from that picture and the depth buffer, and only what the drawn eye cannot see (behind
  close objects) comes from that eye's own last real frame. Both eyes get a new picture every game frame: on the test
  PC about 95 headset fps against about 55 in Native at the same spot. Each drawn eye covers what both eyes see (the two
  eye frusta together, 3 % wider), so the rebuilt eye has picture out to its own outer edge. Trade-off: things whose depth
  is not in the depth buffer (reflections, water, fog, particles, see-through edges) can sit at a slightly wrong depth.
  Needs DLSS or FSR on in the game (the depth comes from the upscaler); without it the log says so.
  Method after the "Stereo Recon v2" (AER-infill) write-up: the drawn eye first, the eye's own last frame only in the
  gaps (measured against the real eye while turning: 28.3 dB against 24.7 dB with the old own-frame-first order).

## 1.3.7

- **Fixed: thin dark horizontal lines in the image (seen with DLSS Quality at some resolutions).** Both eyes of a
  frame get the same DLSS jitter, which needs the game's jitter sequence to be predicted. At some render / output size
  combinations the game uses a sequence the mod cannot predict; the mod still applied its correction, the jitter
  went outside the pixel, and DLSS drew the lines (mostly visible on the sky). The correction is now used only once
  the sequence has been predicted for 256 frames in a row; otherwise each eye keeps the game's own jitter.
- **Frame limiter removed** (added in 1.3.5). It waited before every game frame, and in Native stereo two game frames
  make one headset frame: a limit such as 45 on a 90 Hz headset gave ~22 VR fps with a wait between the left and
  right eye of a pair, and the stereo view broke. Saved `FpsLimit` values and its hotkeys are ignored.
- **Right-eye flashes on uneven frame rates.** When a headset frame ended with only one eye rendered (the game
  repeated an eye), that eye's image was shown to both eyes for one frame: a flash with no depth. The missing eye
  now shows its own last image instead (the headset turns it to the current head pose). The log line "Native
  stereo" counts these ("its last image shown N").
- **Panel dump** (Advanced page, "Dump all panel pages"): saves a PNG of every panel page (long pages in several
  parts) and `settings.md` with every setting shown, its config key, value, default and help text, in
  `<game>\\CDVR\\panel_dump_<date>`. For documentation and bug reports.
- `RecenterKey` from older config files works again (as the recenter hotkey); the old default F8 is ignored because
  F8 now cycles the VR mode. Recenter is set on the Hotkeys tab (F9 by default).

## 1.3.5

- **Stereo reconstruction removed** from the release: VR modes are Native, Mono and Flat (F8 cycles them). A saved
  `VRMode = Recon` opens as Native. Its scene-depth hooks are no longer installed. (The code stays in the source.)
- **First person is only on when you turn it on** (End or the VR panel). Every game start is third person.
  1.3.x wrote the presets' start level as first person whenever First person was saved as on, so every camera
  switch (combat, aiming, mounting, after a cutscene) zoomed back into first person with the head hidden, even after
  turning it off. The presets keep the first-person level, but never start in it.

## 1.3.4 (from the 1.3.3 log: the game quit at startup)

- **Fixed: the game closed itself while loading (1.3.2 / 1.3.3).** The built-in first-person presets added
  `ZoomInDampSpeed` / `ZoomOutDampSpeed` (fast zoom) to every player camera preset. The game accepts those two only
  on lock-on presets: the first camera preset file failed to load (the log shows file 0 and never file 1) and the
  game shut down a few seconds later. They are no longer written. The first-person switch stays fast through the
  zoom steps (one every 30 ms instead of 110 ms); the game's own zoom glide is back.

## 1.3.3 (audit of 1.3.2 with a GPU-less shader test)

The reconstruction shaders were run for the first time outside the game: the real `recon_shader.inc` passes on a
CPU Vulkan driver, against a ray-traced scene and ray-traced eyes (`tools/recon_test`). Found and fixed:

- **Objects painted into the sky**: empty cells where the eye sees past an object's top into the sky were treated as
  gaps and filled with a copy of the background beside them - the object itself. The sky has no parallax: those
  cells now take the picture's sky directly; sky behind an object's side takes the sky just past the object.
  Sky error 17.9 -> 39.2 dB (1.3.1: 37.5).
- **Object outline / tint in the gap fill**: every sample beside a gap mixed in the object (anti-aliased edge texels,
  bilinear taps across the silhouette), which tinted the tile colour correction and the membrane towards the
  object's colour. Samples now take only texels at the surface's own distance and skip the object's anti-aliased
  edge texels; the colour correction uses only the background's border.
- **Fill switching between copies**: the tile samples were re-drawn each frame, so the held offset switched on
  noise; they are now fixed per tile.
- Result on the test scene: gaps 15.6 -> 18.0 dB, gross errors 21 % -> 17 % of gap pixels (1.3.1: 21 %), no object
  colour in any fill, flicker 0.088 -> 0.077 (1.3.1 -> 1.3.3); the eye-size view is 3929 x 2721 for the doc's
  reference headset (doc: 3930 x 2722).
- Not testable here: the D3D12 side (same-frame depth barrier copy, the game's shader compiler). If the game's
  compiler rejects the shaders the log says `Reconstruction: shader ... failed` and the view stays mono.

## 1.3.2 (from the 1.3.1 test log)

- **First person switches at once**: the zoom notches go out every 30 ms (two frames) instead of every 110 ms, and the
  built-in presets set the game's own zoom speeds high (ZoomInDampSpeed / ZoomOutDampSpeed 40 on every player preset),
  so the camera is in first person (and back) right away instead of gliding in.
- **First-person eye 0.35 m forward by default** (Camera tab "Eye Z (forward)", config key now `FpEyeForward`: a saved
  `FpOffsetZ = 0.00` from older versions no longer overrides the new default).
- **Reconstruction view no longer too wide**: the drawn centre view is GOTGVR 0.6.97's "eye size" view - one eye wide
  plus half of the outer strip (hx = wE/2 + cover x (hxFull - wE/2), cover = `ReconEyeCover` 0.5) at the headset's
  pixel density, instead of the full symmetric width + 6 % margin. Pimax Dream Air: about 3930 x 2720 instead of
  4616 x 2832. The last few degrees of each eye's outer edge repeat the picture's rim. View tab "Outer edge drawn".
- **Same-frame depth**: the scene depth is copied at every barrier that takes it out of DEPTH_WRITE (command-list
  ResourceBarrier hook), so the depth used at Present is the depth of the picture being rebuilt. 1.3.1 copied it before
  the next frame's clear - one frame behind, so everything that moved had the wrong depth (the "weird, inconsistent"
  depth). The clear-time copy remains as the self-check fallback when no barrier copy arrives.
- **Infill rebuilt on the doc's performance path**: per eye, per 32 x 32 key tile, one copy offset of the real
  background (35 candidates + last frame's, validated on the gap's sources, scored on the border's real colours, held
  over frames), colour correction, tile fix within 3 tiles, membrane at the borders, 5-tap Catmull-Rom sharp sampling,
  crack rule, and the blend band (R = 6 max(1,b), s = min(0.3 b, 0.9)). Replaces the per-row nearest / soft fill that
  smeared and flickered. View tab: "Infill blend" (`ReconBlend`, 0-3, default 2) and "Infill detail" (`ReconDetail`).
- Removed keys: `ReconCover`, `ReconInfillBlend` (replaced by the above).

## 1.3.1

- **Fixed: the 3D picture was black (only the UI / HUD showed) in every VR mode in 1.3.0.** The new scene-depth copy
  hooks ClearDepthStencilView (command-list slot 47) through the shared vtable hooks, whose fallback for vtables copied
  by another layer (Streamline's command-list proxies) took the first original stored in that slot - a device's slot 47,
  CreatePipelineState. The game's depth clears never ran. The fallback now only takes an original whose vtable has the
  same function in that slot as the copy. `ReconSceneDepth = 0` turns the depth copy off entirely.
- **Native render size matches the headset**: each eye is drawn with the headset's own off-centre field of view
  (Pimax Dream Air: outer side 1.605, nose side 0.918) instead of a centred view as wide as the outer side on both sides.
  Per-eye render 3424 x 2672 instead of 4352 x 2672 at RenderScale 1.0 (about 21 % fewer pixels, the same detail);
  foveated DLSS centres on each eye's optical centre. View tab: "Headset-shaped eyes" (config AsymmetricEyes).

## 1.3.0

- **First person built into the mod (no preset mod to install)**: `fp_presets.cpp` finds the game's camera preset
  loader by signature (`::pa::gameClientScript::loadCameraPreset`, the parse of
  ActionChart/Xml/Description/PlayerCameraPreset*.xml) and hooks the XML parse; the preset text is rewritten in memory
  before the game parses it (`fp_presets_xform.h`): every gameplay Player_* preset (TPS, Aim, lock-on) gets zoom level
  0 on the face bone (B_face_com, or the head bone), no orbit distance, head mesh cut (MeshCutOffset -0.06), the game's
  level-0 DisableOn (weapon out / catch - what threw the camera out in combat) dropped, the character never hidden,
  10 cm near plane, running look-ahead 0; with First person on at start, InitLevel 0 (the game starts in it).
  Inspection, housing, dyeing, mini-game, sequencer and dead cameras are left alone; an installed first-person mod's
  head levels are kept. Camera tab: built-in on / off, eye position (face / head), hide own head (next start).
- The separate first-person preset packs are gone from the release.

## 1.2.1 (from the first 1.2.0 test log)

- **First person rebuilt on TrueFirstPerson 1.35** (credit: timpadge): new VR preset packs - body-locked (recommended)
  and free camera - with the camera on the face bone (B_face_com) and the head mesh cut away; every attribute checked
  against the current exe (EnableLookAtRotate, not read by the game, removed); running look-ahead offsets 0; the
  body-locked version's idle "rest" camera stays in first person. The Realistic First-Person pack stays as an
  alternative. `tools/vr_preset_patch.py` handles both mods.
- **First person switching fixed**: 1.2.0 sent all wheel steps at once (the log: 32 in one burst) - the game took them
  as one step, and toggling while the panel was open added up every toggle. Now only the final on / off is applied when
  the panel closes, one wheel step every 0.1 s; 1 s later the log says how far the camera moved, and a wrong wheel
  direction is detected and corrected automatically.
- **Stereo reconstruction without DLSS / FSR**: the test log had no upscaler at all (no Streamline evaluate), so Recon
  had no depth and showed Mono. The scene depth buffer is now copied right before the game clears it (plain copy, the
  game's state untouched) and used when no upscaler depth is there (one frame behind the picture; DLSS / FSR still
  give same-frame depth).
- **Decoupled pitch** (Camera tab, on by default): the mouse / right stick no longer tilt the VR view up and down; the
  view's pitch is your head's. With head aim, aiming follows the head's pitch. Cutscene cameras keep their pitch.
- **VR panel pointer drift fixed**: the desktop-pointer fallback ran whenever the raw mouse was idle for 0.4 s, and the
  game keeps moving the desktop pointer to its own window centre - the panel pointer drifted on its own. The fallback
  now runs only if the game's raw mouse never reported. Head steering never injects input while the panel is open.

## 1.2.0

- **VR panel restyle**: semi-transparent black plate (no brown tint), gold frame with diamond studs at the middle of
  each edge, filigree corners, a faint engraved ring behind the title; tabs are gold-leaf letters with a cyan glow
  (the active one brightest, gold underline). Every other accent is gold; neutral greys replace the warm browns.
- **Head steering** (Camera tab, new section): the game camera - so the character, the weapon swing, the bow and the
  walking direction - turns to where the head looks. Two independent switches: **in first person** (always, yaw and
  pitch) and **in combat** (for HeadAimCombatHold seconds after an attack input: left / right mouse button, pad RB / RT
  / LB / X / Y / B; yaw only unless HeadAimCombatPitch). The player's own mouse / right stick keeps turning the camera
  (steering pauses while they move). Output through the pad's right stick or relative mouse motion (Auto = the device
  used last; the mouse sensitivity is learned). Works with the head in the camera node (default) and without it; in
  node mode the node gets the steering reference of the same call (no one-frame lag). Hotkeys for both switches.
- **First person: independent eye offsets fixed** - the Z offset moved the camera backwards in 1.1.0 (the game camera's
  local +z is forward); the eye offsets now use the camera's yaw only, so looking up / down no longer swings the eye
  around the head bone. Third-person offsets stay in the full camera frame. New hotkeys for the eye offsets.
- **First-person preset pack**: parry lock-on against large enemies (two presets) and the bow dodge-shot now stay on
  the head bone. `tools/vr_preset_patch.py` rebuilds the VR pack from any version of the first-person mod (after a
  game or mod update).
- **Stereo reconstruction fixed**: the reconstruction took its source camera from the per-eye GPU camera buffer hook
  (cam_prev), a Final Fantasy XVI leftover whose signature does not exist in Crimson Desert, so it was never installed
  and Recon would always have fallen back to Mono. The source view's tangents and near plane now come from the
  projection the mod itself gives the main view.
- **Game-update safety**: every engine hook now has looser fallback signatures (struct offsets, frame sizes, branch
  distances wildcarded; each verified to hit the same address as the exact one on the current exe); the camera-apply
  state offsets and the frame-timer field offsets are read from the matched instructions instead of being fixed;
  CameraApply checks the data it hooks (unit quaternion, finite position) and switches itself off if a game update
  changed the layout. New compatibility report (Advanced -> Game version check, and `compat:` lines in cdvr.log).
- Head aim (bow) now also works in Mono and Recon modes, not only Native.

## 1.1.0

- New VR mode **Recon (stereo reconstruction)**: one game view per frame, both eyes rebuilt from its
  picture and depth (warp.cpp `ReconBuild`, recon_shader.inc) - full frame rate per eye, about twice Native's fps.
  The centre view's depth comes from the upscaler capture (DLSS / FSR); without one the frame is shown as Mono.
  Options: depth strength, close-object limit, infill softness, drawn margin (View); gap reach, edge guard, show
  rebuilt areas (Advanced).
- **First person** (End, Camera tab): zooms the game camera fully in onto the head-bone zoom level of the first-person
  camera presets (bundled VR pack, from "Realistic First-Person Camera"), back out when switched off, again after
  cutscenes; head-bob filter on the camera node, eye offsets X / Y / Z; cutscene cameras untouched.
- **Camera tab**: third-person camera offsets X / Y / Z on the camera node (render, aim, culling follow), offset step.
- **VR panel rewritten** on GOTGVR's vrkit: tabs with sections (View, Camera, HUD, Graphics, Screen, Advanced,
  Effects, Hotkeys), button rows, the mouse (point, click, drag, wheel), the Crimson theme (gold on black glass, cyan
  tabs, Cinzel / Marcellus embedded), live opacity.
- **Hotkeys tab** (key and / or pad combination per function). Defaults as GOTGVR: Insert / L3+R3, F9 recenter,
  Delete screenshot, F6 flat, F7 HUD, End first person, F8 VR mode. `RecenterKey` is ignored now.
- **Raw Input hook**: the panel's mouse; while the panel is open the game gets no mouse motion, clicks, wheel or key
  presses (releases pass).
- **Screenshots**: PNG (WIC, written on a worker thread) of the left eye or both eyes, `CDVR\screenshots`.
- **Frame limiter** (FpsLimit) at the game's Present.
- vrkit input: only the connected XInput slot is read every frame (empty slots once a second): less time at Present.
- Builds with clang + mingw-w64 (`build_mingw.sh`), no Windows SDK needed.

## 1.0rc1

First public release candidate.

- Native stereo with a held game clock for the right eye, camera sync and per-eye offset in the camera node.
- Per-eye DLSS (history, previous camera, rebuilt motion vectors, shared jitter); foveated DLSS; DLSS model selection.
- Foveated rendering (VRS tier 2).
- Head aim (bow crosshair / Q-LT / always) with an aim-locked HUD.
- HUD on its own panel, including the minimap / quest group and the d-pad wheel menus.
- Cutscenes in full-view VR: cinematic black bars removed, head tracking and stereo on cutscene cameras.
- Characters are no longer culled at the edge of a wide headset view.
- Depth of field, motion blur and cinematic effects off; cutscene 30 fps cap removed.
- In-headset settings menu; defaults: Native, foveated DLSS 0.50, foveated rendering on.
- Engine hooks found by signature with function starts from the exe's unwind table, so they survive game updates
  (verified on the November 26, 2026 game update).

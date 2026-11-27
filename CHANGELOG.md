# Changelog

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

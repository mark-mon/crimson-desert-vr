# Building CDVR

CDVR is a single `dxgi.dll` (a proxy for the system `dxgi.dll`). It is cross-compiled from Linux with LLVM's
`clang-cl` and `lld-link` against the MSVC and Windows SDK headers and libraries.

## What you need

- **LLVM 22 or newer** with `bin/clang-cl` and `bin/lld-link`.
- **A Windows sysroot** (call it the toolchain folder), copied from a Windows machine with Visual Studio 2022 and the
  Windows SDK 10.0.28000.0:

  ```
  <toolchain>/include                          MSVC include   (VC\Tools\MSVC\<ver>\include)
  <toolchain>/lib/x64                          MSVC libs      (VC\Tools\MSVC\<ver>\lib\x64)
  <toolchain>/Include/10.0.28000.0/{ucrt,um,shared}
  <toolchain>/Lib/10.0.28000.0/{ucrt,um}/x64
  ```

  File name case does not matter: `build.sh` creates a case-insensitive overlay for clang and lld.
  For another SDK version, change `SDK=` at the top of `build.sh`.
- `python3` (used by `build.sh` to write the overlay).

## Build

```sh
TOOLCHAIN=/path/to/toolchain LLVM=/path/to/llvm ./build.sh
```

Output in `build/`: `dxgi.dll`, `dxgi.pdb` and `openxr_loader.dll` (copied from `third_party/openxr/bin`).
Third-party objects (MinHook, Dear ImGui) are compiled once and reused; delete `build/` for a clean build.

## Layout

| Folder | Contents |
| --- | --- |
| `src/` | The mod: proxy, engine hooks, stereo, Streamline / DLSS, OpenXR output, HUD, menu options |
| `vrkit/` | Shared VR toolkit: in-headset ImGui menu (D3D12), options store, pad input |
| `third_party/` | MinHook, OpenXR headers + loader, RenderDoc API header |

`src/version.h` holds the version string shown in the log and the menu title.

## Logging

The mod writes `cdvr.log` next to the game exe. It records the game build (PE timestamp, file size), every engine
signature that was found or not found, and periodic performance and stereo statistics. `VerboseLog = 1` in
`cdvr_config.txt` adds more detail.

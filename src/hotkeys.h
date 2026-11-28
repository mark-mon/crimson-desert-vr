#pragma once
// CDVR 1.1: hotkeys (VR panel tab "Hotkeys"). See hotkeys.cpp.
namespace vrkit { class Options; }
namespace hotkeys {
void Register(vrkit::Options& o);   // while the panel's options are registered: one row per function
void Start();                       // after the panel exists (its input settings): key thread
void Run();                         // present thread, every frame: run what was pressed
}  // namespace hotkeys

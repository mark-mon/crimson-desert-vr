#pragma once
// CDVR 1.3: first person built in - see fp_presets_xform.h. Hooks the game's XML parse for its player camera presets
// and rewrites them in memory (nothing is installed, the game files are never touched).
namespace fppresets {
void Install();               // starts a thread: finds the preset loader by signature, hooks the XML parse
bool Applied();               // the presets of this session were rewritten (first person available)
bool StartedInFirstPerson();  // they were rewritten with InitLevel 0 (the game starts in first person)
const char* Status();
}  // namespace fppresets

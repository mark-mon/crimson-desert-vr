#pragma once
// CDVR 1.1: Raw Input (the game's mouse and keyboard) - the VR panel's mouse, the game kept from input while the panel
// is open, wheel injection for first person. See rawinput_hook.cpp.
namespace rawinput {
void Install();                 // once, early (import table of the game)
void PanelFrame(bool open);     // present thread: the desktop pointer feeds the panel when raw input does not
bool InjectWheel(int notches, bool quiet = false);  // + = wheel up (away from you)
bool GameMouseReporting();
bool InjectMouseMove(int dx, int dy);   // head steering (relative counts)
long MsSinceUserMouseMove();           // the player's own mouse motion (not ours)
long MsSinceMouseAttack();             // left / right button press (huge if never)
void Report();                  // log counters (called every few seconds)
}  // namespace rawinput

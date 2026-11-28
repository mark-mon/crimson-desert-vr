#pragma once
// CDVR 1.1: frame limiter at the game's Present (FpsLimit). See framelimit.cpp.
namespace framelimit {
void BeforePresent();   // game's present thread, before the real Present (and before the VR frame is submitted)
}

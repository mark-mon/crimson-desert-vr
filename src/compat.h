#pragma once
// CDVR 1.1: game-version compatibility report. Every engine hook is found by signature at start-up (no fixed
// addresses); each one reports here whether it was found (and by which signature variant), so the panel's Advanced tab
// and cdvr.log show at once what a game update broke. Missing hooks switch only their own feature off.
namespace compat {
void Note(const char* what, bool found, int variant);   // variant 0 = exact signature, >0 = fallback
void LayoutProblem(const char* what);                   // a hooked structure did not look as expected: feature off
const char* Summary();                                  // "12 / 12 hooks, 1 by fallback"
const char* Details();                                  // one line per hook
}  // namespace compat

#pragma once
// CDVR: cinematic letterbox removal. In cinematics the game limits the 3D scene to a 2.35:1 band of the view and
// fills the rest with black, computed from the eye's (square) aspect: in VR that is ~29 % of the view at the top and
// the bottom. One global byte switches the whole feature (the "ClearLetterBoxDepth" pass and the view constants
// read it); the mod keeps it at 0 while RemoveLetterbox is on (test 131). The UI bars are keyed out of the HUD.
namespace letterbox {
void Install();
}

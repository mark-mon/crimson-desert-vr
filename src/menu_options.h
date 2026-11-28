#pragma once
#include <d3d12.h>
#include "vrkit_menu_placement.h"

// CDVR adapter for the vrkit in-headset settings menu (D3D12 backend). Registers the config.txt options and
// applies changes live where the mod can; the rest are marked "restart". Saved to config.txt when the menu closes.
namespace menu_options {


bool Init(ID3D12Device* dev, int framesInFlight);  // once, on the render thread, after the D3D12 device exists
const vrkit::menu::Placement& Placement();
void SetVrMode(int vrMode);   // 0 flat, 1 mono, 2 native, 4 reconstruction (hotkeys, panel)
void PerFrame();              // present thread, every frame (MenuFrame): hotkeys, first person, the panel's mouse

}  // namespace menu_options

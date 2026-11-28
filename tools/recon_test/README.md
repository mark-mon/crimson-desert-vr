# Reconstruction shader test (no Windows / game / GPU needed)

Runs the real `src/recon_shader.inc` passes (Clear, Forward, Tiles, Resolve, Blend) on Mesa lavapipe (Vulkan on the
CPU) through dxc's SPIR-V output, on a ray-traced test scene, and compares both rebuilt eyes with ray-traced ground
truth (seen / disoccluded / outside the drawn view / sky; low-frequency error and frame-to-frame flicker).

    apt install mesa-vulkan-drivers libvulkan-dev        # + dxc in /tmp/dxc
    g++ -O2 -std=c++17 rh.cpp -o rh -lvulkan
    ./spv.sh ../../src/recon_shader.inc spv Clear Forward Tiles Resolve Blend
    python3 scene.py gen /tmp/rt 6 new          # 6 frames, camera moving 1 cm / frame
    ./rh spv /tmp/rt 6 new                       # RDEBUG=1: gap colours, RBLEND=0: no blend band
    python3 scene.py eval /tmp/rt 6 new          # metrics + /tmp/rt/new_f0.png (out | truth / error | mask)

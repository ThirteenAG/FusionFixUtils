#pragma once
#include <functional>
#include <string>
#include <vector>
#include <cstdint>

namespace asi_overlay { class Overlay; }

namespace overlay_picture
{
    constexpr int Width = 1280, Height = 720;
    using Image = std::vector<uint32_t>; // BGRX
    void Check(asi_overlay::Overlay& overlay, const std::string& name, const std::function<Image()>& frame);
    void Direct3D6();
    void Direct3D7();
    void Direct3D8();
    void Direct3D12();
    void OpenGL();
    void VulkanFrames();
}

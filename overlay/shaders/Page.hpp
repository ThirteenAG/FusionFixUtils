#pragma once
#ifdef ASI_OVERLAY
#include "Device.hpp"
#include "Editor.hpp"

namespace asi_overlay::shaders
{
    template<class Vertex, class Pixel, class Device>
    void Attach(Device* device, bool externalFrame = false, bool frame = false)
    {
        if (!device)
            return;
        using State = Capture<Device, Vertex, Pixel>;
        auto state = State::Attach(device, externalFrame);
        if (frame && State::active)
            state->Frame();
        RegisterPage(state);
    }

    template<class Device>
    void Attach8(Device* device)
    {
        Attach<DWORD, DWORD>(device);
    }
}
#endif

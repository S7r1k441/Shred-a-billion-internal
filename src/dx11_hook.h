#pragma once

namespace overlay
{
    bool Init();          // hooks IDXGISwapChain::Present / ResizeBuffers
    bool MenuOpen();
}

#pragma once

namespace menu
{
    void Style();     // red accent theme
    void Render();    // the trainer window (only while open)
    void DrawEsp();   // world markers, always
    void RenderAlways(bool menuOpen);   // toasts, watermark (when closed)
}

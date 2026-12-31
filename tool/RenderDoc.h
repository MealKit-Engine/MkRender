#pragma once

// RenderDoc's in-application API (third_party/renderdoc): only when RenderDoc started this program, so its library is already loaded
namespace mkrender::tool {

bool renderDocAttached();
void renderDocCapture(); // the next frame; RenderDoc shows it in its list. No-op when not attached

} // namespace mkrender::tool

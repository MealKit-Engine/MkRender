#include "RenderDoc.h"

#include "renderdoc_app.h"

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <dlfcn.h>
#endif

namespace mkrender::tool {
namespace {

RENDERDOC_API_1_0_0* find() {
    pRENDERDOC_GetAPI get = nullptr;
#ifdef _WIN32
    if (const HMODULE module = GetModuleHandleA("renderdoc.dll")) get = reinterpret_cast<pRENDERDOC_GetAPI>(GetProcAddress(module, "RENDERDOC_GetAPI"));
#else
    if (void* module = dlopen("librenderdoc.so", RTLD_NOW | RTLD_NOLOAD)) get = reinterpret_cast<pRENDERDOC_GetAPI>(dlsym(module, "RENDERDOC_GetAPI"));
#endif
    void* api = nullptr;
    return get && get(eRENDERDOC_API_Version_1_0_0, &api) == 1 ? static_cast<RENDERDOC_API_1_0_0*>(api) : nullptr;
}

RENDERDOC_API_1_0_0* api() {
    static RENDERDOC_API_1_0_0* const found = find();
    return found;
}

} // namespace

bool renderDocAttached() { return api() != nullptr; }

void renderDocCapture() {
    if (api()) api()->TriggerCapture();
}

} // namespace mkrender::tool

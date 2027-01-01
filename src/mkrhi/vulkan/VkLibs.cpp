// External library implementations (warnings off, engine/CMakeLists.txt): volk (loader), VMA (memory allocation)
#include "Vk.h"

#include "volk.c"

#define VMA_IMPLEMENTATION
#include <vk_mem_alloc.h>

#if defined(__APPLE__) && TARGET_OS_IPHONE
#include <dlfcn.h>
#endif

namespace mkrhi {

// iOS has no Vulkan loader and no folder to install one: MoltenVK is a framework inside the app (volk only tries paths of macOS)
VkResult loadVulkan() {
#if defined(__APPLE__) && TARGET_OS_IPHONE
    void* library = dlopen("@executable_path/Frameworks/MoltenVK.framework/MoltenVK", RTLD_NOW | RTLD_LOCAL);
    const auto entry = library ? reinterpret_cast<PFN_vkGetInstanceProcAddr>(dlsym(library, "vkGetInstanceProcAddr")) : nullptr;
    if (!entry) return VK_ERROR_INITIALIZATION_FAILED;
    volkInitializeCustom(entry);
    return VK_SUCCESS;
#else
    return volkInitialize();
#endif
}

} // namespace mkrhi

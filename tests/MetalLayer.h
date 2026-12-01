#pragma once

// macOS test window: a bare CAMetalLayer at the shot size, never shown (MoltenVK presents into its drawables, and the tests read
// back the frame, so no NSWindow is needed). Made through the Objective-C runtime so the tests stay plain C++.
#include <CoreGraphics/CGGeometry.h>
#include <objc/message.h>
#include <objc/runtime.h>

namespace mktest {

inline void* makeMetalLayer(unsigned width, unsigned height) {
    using Send = id (*)(id, SEL);
    id cls = reinterpret_cast<id>(objc_getClass("CAMetalLayer"));
    if (!cls) return nullptr;
    id layer = reinterpret_cast<Send>(objc_msgSend)(cls, sel_registerName("layer"));
    if (!layer) return nullptr;
    reinterpret_cast<id (*)(id, SEL)>(objc_msgSend)(layer, sel_registerName("retain"));
    const CGSize size = CGSizeMake(width, height);
    reinterpret_cast<void (*)(id, SEL, CGSize)>(objc_msgSend)(layer, sel_registerName("setDrawableSize:"), size);
    reinterpret_cast<void (*)(id, SEL, CGRect)>(objc_msgSend)(layer, sel_registerName("setFrame:"), CGRectMake(0, 0, width, height));
    return layer;
}

inline void releaseMetalLayer(void* layer) {
    if (layer) reinterpret_cast<void (*)(id, SEL)>(objc_msgSend)(static_cast<id>(layer), sel_registerName("release"));
}

} // namespace mktest

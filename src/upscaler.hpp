#pragma once

#include "config.hpp"

#include <cstdint>
#include <vector>

namespace gp2 {

// High-speed CPU-side Retina HD upscaler running on the macOS main render thread
// (zero impact on GP2's x86 emulation thread).
class FrameUpscaler {
public:
    static const char* mode_name(UpscalerMode mode);
    static bool uses_2x_buffer(UpscalerMode mode);

    // Upscales src (w x h ARGB8888) into dst (2w x 2h ARGB8888) for 2x modes.
    // Returns output dimensions in out_w, out_h.
    static void upscale_2x(UpscalerMode mode,
                           const uint32_t* src, uint16_t w, uint16_t h,
                           std::vector<uint32_t>& dst,
                           uint16_t& out_w, uint16_t& out_h);
};

} // namespace gp2

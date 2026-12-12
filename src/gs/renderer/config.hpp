/*
    This file is part of the Iris PlayStation 2 emulator project.
    Hosted at https://github.com/allkern/iris

    MIT License

    Copyright (c) 2026 Allkern/Lycoder (Lisandro Alarcón)

    Permission is hereby granted, free of charge, to any person obtaining a copy
    of this software and associated documentation files (the "Software"), to deal
    in the Software without restriction, including without limitation the rights
    to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
    copies of the Software, and to permit persons to whom the Software is
    furnished to do so, subject to the following conditions:

    The above copyright notice and this permission notice shall be included in all
    copies or substantial portions of the Software.

    THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
    IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
    FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
    AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
    LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
    OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
    SOFTWARE.
*/

#pragma once

namespace iris::gs::renderer {

struct HardwareConfig {
    int internal_resolution = 0;
    bool ssaa = false;
    bool upscale_2d = false;
    int color_depth = 0;
    bool force_progressive = false;
    bool overscan = false;
    bool crtc_offsets = false;
    bool disable_mipmaps = false;
    bool unsynced_readbacks = false;
    bool backbuffer_promotion = false;
    bool allow_blend_demote = false;
    bool invert_fields = false;

    // Analog video
    bool enable_analog_video = false;
    int analog_cable = 0;
    int analog_system = 2;
    bool line_comb = false;
    bool skip_notch = false;

    bool operator==(const HardwareConfig&) const = default;
};

}

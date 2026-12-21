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

#include <array>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "ps2_decl.hpp"
#include "gs/gs.hpp"
#include "gs/renderer/renderer.hpp"
#include "gs/renderer/config.hpp"

#include "emu.hpp"
#include "imgui.hpp"
#include "input.hpp"
#include "platform.hpp"
#include "render.hpp"
#include "slirp.hpp"

namespace iris {

struct Instance;

enum : int {
    TWEAK_AUTO,
    TWEAK_ENABLED,
    TWEAK_DISABLED
};

struct SystemSettings {
    int model = ps2::AUTO;
    int video_mode = gs::VIDEO_MODE_AUTO;
    int timescale = 1;
    bool autostart = true;
    bool skip_fmv = false;
    bool frame_pipelining = true;
    int emulate_mmu = TWEAK_AUTO;
    int spu2_sync = TWEAK_AUTO;
    bool enable_patches = true;
    bool enable_tweaks = true;
    bool apply_patches_on_insert = true;

    bool operator==(const SystemSettings&) const = default;
};

struct NetworkSettings {
    std::array <uint8_t, 6> mac_address = {};
    slirp::Config slirp;

    bool operator==(const NetworkSettings&) const = default;
};

struct LoggingSettings {
    bool to_console = true;
    bool to_file = true;
    std::string path = "";

    bool operator==(const LoggingSettings&) const = default;
};

struct ArcadeSettings {
    bool cache_files = false;
    bool dongle_boot = true;
    bool rgb_level = false;
    bool monitor_frequency = true;
    bool video_sync = false;

    bool operator==(const ArcadeSettings&) const = default;
};

struct ModchipSettings {
    bool enabled = false;
    std::string flash_path = "";

    bool operator==(const ModchipSettings&) const = default;
};

struct MagicGateSettings {
    bool enabled = true;
    std::string civ_path = "";
    std::string cks_path = "";
    std::string eks_path = "";
    std::string kek_path = "";
    std::string kelf_kbit_path = "";
    std::string kelf_kc_path = "";

    bool operator==(const MagicGateSettings&) const = default;
};

struct PathSettings {
    std::string bios_path = "";
    std::array <std::string, emu::ARCADE_BIOS_COUNT> arcade_bios_paths = {};
    std::string rom1_path = "";
    std::string rom2_path = "";
    std::string nvram_path = "";
    std::string flash_path = "";
    std::string hdd_path = "";
    std::array <std::string, 2> wega_nand_paths = {};
    bool auto_paths = true;

    bool operator==(const PathSettings&) const = default;
};

struct InputSettings {
    std::string gcdb_path = "";
    float pointer_sensitivity = 1.0f;
    bool arcade_pointer_grab = false;
    std::vector <Mapping> maps;

    bool operator==(const InputSettings&) const = default;
};

struct GraphicsSettings {
    unsigned int renderer_backend = gs::renderer::BACKEND_HARDWARE;
    int aspect_mode = render::AUTO;
    float scale = 1.5f;
    int filter = render::BILINEAR;
    int angle = 0;
    bool fullscreen = false;
    int present_mode = render::FPS_60;
    int frame_pacing = render::PACING_STEADY;
    bool integer_scaling = false;
    bool flip_x = false;
    bool flip_y = false;
    bool remember_window_size = false;
    bool no_decorations = false;
    gs::renderer::HardwareConfig hardware;

    bool operator==(const GraphicsSettings&) const = default;
};

struct VulkanSettings {
    int physical_device = -1;
    bool enable_validation_layers = false;

    bool operator==(const VulkanSettings&) const = default;
};

struct ShaderSettings {
    bool enabled = false;

    bool operator==(const ShaderSettings&) const = default;
};

struct UiSettings {
    int theme = imgui::GRANITE_NEO;
    float scale = 1.0f;
    bool enable_viewports = true;
    bool confirm_exit = true;
    bool warn_unknown_files = true;
    std::array <float, 4> background_color = { 11 / 255.0f, 11 / 255.0f, 13 / 255.0f, 1.0f };
    int codeview_color_scheme = 0;
    float codeview_font_scale = 1.0f;
    bool codeview_use_theme_background = true;

#ifdef _WIN32
    int windows_titlebar_style = IRIS_TITLEBAR_SEAMLESS;
    bool windows_enable_borders = true;
#endif

#ifdef IRIS_HAS_DARK_TITLEBAR
    bool dark_titlebar = true;
#endif

    bool operator==(const UiSettings&) const = default;
};

struct ScreenshotSettings {
    int format = render::PNG;
    int jpg_quality_mode = render::MAXIMUM;
    int jpg_quality = 50;
    int mode = render::INTERNAL;
    bool shader_processing = false;

    bool operator==(const ScreenshotSettings&) const = default;
};

struct LibrarySettings {
    bool recursive = true;
    bool show_on_startup = true;
    bool download_covers = true;
    bool hide_track_files = true;

    bool operator==(const LibrarySettings&) const = default;
};

struct UpdateSettings {
    bool check_on_startup = true;

    bool operator==(const UpdateSettings&) const = default;
};

struct DeviceSettings {
    std::string host_path = "";
    bool host_from_elf = false;
    std::vector <std::pair <std::string, std::string>> maps;

    bool operator==(const DeviceSettings&) const = default;
};

struct Settings {
    SystemSettings system;
    NetworkSettings network;
    LoggingSettings logging;
    ArcadeSettings arcade;
    ModchipSettings modchip;
    MagicGateSettings magicgate;
    PathSettings paths;
    InputSettings input;
    GraphicsSettings graphics;
    VulkanSettings vulkan;
    ShaderSettings shaders;
    UiSettings ui;
    ScreenshotSettings screenshots;
    LibrarySettings library;
    UpdateSettings updates;
    DeviceSettings devices;

    bool operator==(const Settings&) const = default;
};

namespace settings {
    bool init(Instance* iris);
    void save(Instance* iris);
    void close(Instance* iris);
    void apply_device_maps(Instance* iris);
    void apply_p2io(Instance* iris);
    void apply_mg_keys(Instance* iris);
    void apply_card_magicgate(Instance* iris, int slot);
    void apply_magicgate(Instance* iris);
    void apply_modchip(Instance* iris);
    void apply_wega(Instance* iris);
    void apply_arcade_dip_switches(Instance* iris);
}

}

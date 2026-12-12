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

#include "iris.hpp"
#include "imgui.h"

#include <dwmapi.h>
#include <io.h>

namespace iris::platform {

static bool stream_is_open(FILE* stream) {
    int fd = _fileno(stream);

    return fd >= 0 && _get_osfhandle(fd) != -1;
}

void init_console() {
    static bool done = false;

    if (done)
        return;

    done = true;

    if (AttachConsole(ATTACH_PARENT_PROCESS)) {
        FILE* f = nullptr;

        if (!stream_is_open(stdout))
            freopen_s(&f, "CONOUT$", "w", stdout);

        if (!stream_is_open(stderr))
            freopen_s(&f, "CONOUT$", "w", stderr);
    }

    HANDLE handles[] = {
        GetStdHandle(STD_OUTPUT_HANDLE),
        GetStdHandle(STD_ERROR_HANDLE)
    };

    for (HANDLE handle : handles) {
        DWORD mode = 0;

        if (!handle || handle == INVALID_HANDLE_VALUE)
            continue;

        if (!GetConsoleMode(handle, &mode))
            continue;

        SetConsoleMode(handle, mode | ENABLE_VIRTUAL_TERMINAL_PROCESSING);
    }
}

bool init(Instance* iris) {
    if (!SetPriorityClass(GetCurrentProcess(), HIGH_PRIORITY_CLASS)) {
        DWORD dwError = GetLastError();

        iris_error(&iris->log.platform, "Failed to request higher priority class (%d)\n", dwError);
    } else {
        iris_info(&iris->log.platform, "Got higher priority class");
    }

    apply_settings(iris);

    return true;
}

static bool apply_to_window(Instance* iris, HWND hwnd) {
    if (!hwnd)
        return false;

    COLORREF border_color = iris->settings.ui.windows_enable_borders ? DWMWA_COLOR_DEFAULT : DWMWA_COLOR_NONE;

    if (!SUCCEEDED(DwmSetWindowAttribute(
        hwnd,
        DWMWINDOWATTRIBUTE::DWMWA_BORDER_COLOR,
        &border_color,
        sizeof(border_color)
    ))) {
        return false;
    }

    if (iris->settings.ui.windows_titlebar_style == IRIS_TITLEBAR_DEFAULT) {
        BOOL dark_mode = iris->settings.ui.dark_titlebar;

        if (!SUCCEEDED(DwmSetWindowAttribute(
            hwnd,
            DWMWINDOWATTRIBUTE::DWMWA_USE_IMMERSIVE_DARK_MODE,
            &dark_mode,
            sizeof(BOOL)
        ))) {
            iris_error(&iris->log.platform, "Failed to set immersive dark mode");

            return false;
        }
    }

    bool result = false;

    switch (iris->settings.ui.windows_titlebar_style) {
        case IRIS_TITLEBAR_DEFAULT: {
            COLORREF color = DWMWA_COLOR_DEFAULT;

            result = SUCCEEDED(DwmSetWindowAttribute(
                hwnd,
                DWMWINDOWATTRIBUTE::DWMWA_CAPTION_COLOR,
                &color,
                sizeof(color)
            ));
        } break;

        case IRIS_TITLEBAR_SEAMLESS: {
            COLORREF color = 0;

            ImVec4 menubar_color = ImGui::GetStyleColorVec4(ImGuiCol_MenuBarBg);

            color = (uint32_t)(menubar_color.x * 255) |
                    ((uint32_t)(menubar_color.y * 255) << 8) |
                    ((uint32_t)(menubar_color.z * 255) << 16);

            result = SUCCEEDED(DwmSetWindowAttribute(
                hwnd,
                DWMWINDOWATTRIBUTE::DWMWA_CAPTION_COLOR,
                &color,
                sizeof(color)
            ));
        } break;
    }

    // ShowWindow(hwnd, SW_MINIMIZE);
    // ShowWindow(hwnd, SW_RESTORE);

    return result;
}

bool apply_settings(Instance* iris) {
    SDL_PropertiesID props = SDL_GetWindowProperties(iris->window);

    bool result = apply_to_window(iris, (HWND)SDL_GetPointerProperty(props, SDL_PROP_WINDOW_WIN32_HWND_POINTER, NULL));

    ImGuiPlatformIO& platform_io = ImGui::GetPlatformIO();

    for (int i = 1; i < platform_io.Viewports.Size; i++) {
        HWND hwnd = (HWND)platform_io.Viewports[i]->PlatformHandleRaw;

        if (hwnd)
            result &= apply_to_window(iris, hwnd);
    }

    return result;
}

void set_menubar(Instance* iris, const std::vector <menu::Node>& nodes) {}

void destroy(Instance* iris) {}

}
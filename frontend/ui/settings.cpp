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

#include <algorithm>
#include <vector>
#include <string>
#include <cctype>
#include <cstring>
#include <filesystem>
#include <functional>
#include <random>

#include "iris.hpp"

#include "misc/cpp/imgui_stdlib.h"
#include "res/IconsMaterialSymbols.h"
#include "portable-file-dialogs.h"
#include "ps2.hpp"
#include "settings.hpp"
#include "imgui.hpp"
#include "imgui_internal.h"
#include "iop/mg.hpp"

namespace iris {

static bool hovered = false;
static std::string tooltip = "";

static float segment_width(const char* const* labels, int count) {
    using namespace ImGui;

    float width = 0.0f;

    for (int i = 0; i < count; i++) {
        float w = CalcTextSize(labels[i]).x;

        if (w > width) width = w;
    }

    return width + GetStyle().FramePadding.x * 2.0f + 12.0f;
}

struct ResetPrompt {
    const char* setting = "";
    std::string detail = "";

    std::function<void()> apply;

    bool pending = false;
    bool deferred = false;
};

static ResetPrompt reset_prompt;

static void request_reset(const char* setting, std::string detail, std::function<void()> apply) {
    reset_prompt.setting = setting;
    reset_prompt.detail = std::move(detail);
    reset_prompt.apply = std::move(apply);
    reset_prompt.pending = true;
}

static void draw_reset_prompt(Instance* iris) {
    using namespace ImGui;

    if (reset_prompt.pending) {
        OpenPopup("###resetprompt");

        reset_prompt.pending = false;
    }

    ImGuiWindowFlags flags = ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings;

    if (GetIO().ConfigFlags & ImGuiConfigFlags_ViewportsEnable && !GetIO().ConfigViewportsNoDecoration)
        flags |= ImGuiWindowFlags_NoTitleBar;

    ImGuiWindowClass window_class;

    window_class.ViewportFlagsOverrideSet = ImGuiViewportFlags_NoAutoMerge;

    SetNextWindowClass(&window_class);
    SetNextWindowPos(GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));

    if (!BeginPopupModal("Reset required###resetprompt", nullptr, flags))
        return;

    PushFont(iris->ui.font_heading);
    Text("%s", reset_prompt.setting);
    PopFont();

    Spacing();

    TextUnformatted(reset_prompt.detail.c_str());

    Spacing();
    TextDisabled(ICON_MS_WARNING " Resetting now will lose any unsaved progress.");
    Spacing();
    Separator();
    Spacing();

    if (Button("Reset now")) {
        reset_prompt.apply();

        patches::reapply(iris);

        ps2::reset(iris->ps2);

        reset_prompt.deferred = false;

        CloseCurrentPopup();
    } SameLine();

    if (Button("Later")) {
        reset_prompt.deferred = true;

        CloseCurrentPopup();
    }

    EndPopup();
}

static bool restore_prompt_pending = false;

static void draw_restore_prompt(Instance* iris) {
    using namespace ImGui;

    if (restore_prompt_pending) {
        OpenPopup("###restoreprompt");

        restore_prompt_pending = false;
    }

    ImGuiWindowFlags flags = ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings;

    if (GetIO().ConfigFlags & ImGuiConfigFlags_ViewportsEnable && !GetIO().ConfigViewportsNoDecoration) {
        flags |= ImGuiWindowFlags_NoTitleBar;
    }

    ImGuiWindowClass window_class;

    window_class.ViewportFlagsOverrideSet = ImGuiViewportFlags_NoAutoMerge;

    SetNextWindowClass(&window_class);
    SetNextWindowPos(GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5F, 0.5F));

    if (!BeginPopupModal("Restore previous version###restoreprompt", nullptr, flags)) {
        return;
    }

    const std::string& previous = iris->updates.previous_version;
    const bool in_game = !iris->loaded.empty() || !iris->arcade_id.empty();

    PushFont(iris->ui.font_heading);

    if (previous.empty()) {
        TextUnformatted("Restore the previous version?");
    } else {
        Text("Restore Iris %s?", previous.c_str());
    }

    PopFont();

    Spacing();

    Text("Iris will restart into the version you had before updating.");
    Text("You can switch back to Iris %s the same way.", STR(_IRIS_VERSION));

    if (in_game) {
        // To-do: Add chance to show an image with a cool skull that says:
        //        "are you sure you want to update iris?"
        //        "all unsaved progress will be lost"

        Spacing();
        TextDisabled(ICON_MS_WARNING " All unsaved changes will be lost.");
    }

    Spacing();
    Separator();
    Spacing();

    if (Button("Restore and restart")) {
        restore_previous_version(iris);

        CloseCurrentPopup();
    } SameLine();

    if (Button("Cancel")) {
        CloseCurrentPopup();
    }

    EndPopup();
}

Mapping* get_input_mapping(Instance* iris, int slot) {
    if (iris->input.input_map[slot] == -1)
        return nullptr;

    return &iris->settings.input.maps[iris->input.input_map[slot]];
}

const char* get_input_name(InputAction action) {
    switch (action) {
        case IRIS_DS_BT_SELECT: return "Select";
        case IRIS_DS_BT_L3: return "L3";
        case IRIS_DS_BT_R3: return "R3";
        case IRIS_DS_BT_START: return "Start";
        case IRIS_DS_BT_UP: return "D-pad Up";
        case IRIS_DS_BT_RIGHT: return "D-pad Right";
        case IRIS_DS_BT_DOWN: return "D-pad Down";
        case IRIS_DS_BT_LEFT: return "D-pad Left";
        case IRIS_DS_BT_L2: return "L2";
        case IRIS_DS_BT_R2: return "R2";
        case IRIS_DS_BT_L1: return "L1";
        case IRIS_DS_BT_R1: return "R1";
        case IRIS_DS_BT_TRIANGLE: return "Triangle";
        case IRIS_DS_BT_CIRCLE: return "Circle";
        case IRIS_DS_BT_CROSS: return "Cross";
        case IRIS_DS_BT_SQUARE: return "Square";
        case IRIS_DS_BT_ANALOG: return "Analog";
        case IRIS_DS_AX_RIGHTV_POS: return "Right Stick Vertical+";
        case IRIS_DS_AX_RIGHTV_NEG: return "Right Stick Vertical-";
        case IRIS_DS_AX_RIGHTH_POS: return "Right Stick Horizontal+";
        case IRIS_DS_AX_RIGHTH_NEG: return "Right Stick Horizontal-";
        case IRIS_DS_AX_LEFTV_POS: return "Left Stick Vertical+";
        case IRIS_DS_AX_LEFTV_NEG: return "Left Stick Vertical-";
        case IRIS_DS_AX_LEFTH_POS: return "Left Stick Horizontal+";
        case IRIS_DS_AX_LEFTH_NEG: return "Left Stick Horizontal-";

        case IRIS_S14X_SW_DOWN: return "System 147/148 Down";
        case IRIS_S14X_SW_UP: return "System 147/148 Up";
        case IRIS_S14X_SW_ENTER: return "System 147/148 Enter";
        case IRIS_S14X_SW_TEST: return "System 147/148 Test";
        case IRIS_S14X_SW_SERVICE: return "System 147/148 Service";
        case IRIS_S14X_SW_P1_START: return "System 147/148 P1 Start";
        case IRIS_S14X_SW_P2_START: return "System 147/148 P2 Start";
        case IRIS_S14X_SW_P3_START: return "System 147/148 P3 Start";
        case IRIS_S14X_SW_P4_START: return "System 147/148 P4 Start";

        case IRIS_S2X6_SW_COIN1: return "Arcade Coin 1";
        case IRIS_S2X6_SW_COIN2: return "Arcade Coin 2";
        case IRIS_P2IO_SW_CARD1: return "Python 2 Insert Card 1";
        case IRIS_P2IO_SW_CARD2: return "Python 2 Insert Card 2";
        case IRIS_S2X6_SW_TEST: return "System 246/256 Test";

        case IRIS_RM_DIGIT_1: return "DVD Remote 1";
        case IRIS_RM_DIGIT_2: return "DVD Remote 2";
        case IRIS_RM_DIGIT_3: return "DVD Remote 3";
        case IRIS_RM_DIGIT_4: return "DVD Remote 4";
        case IRIS_RM_DIGIT_5: return "DVD Remote 5";
        case IRIS_RM_DIGIT_6: return "DVD Remote 6";
        case IRIS_RM_DIGIT_7: return "DVD Remote 7";
        case IRIS_RM_DIGIT_8: return "DVD Remote 8";
        case IRIS_RM_DIGIT_9: return "DVD Remote 9";
        case IRIS_RM_DIGIT_0: return "DVD Remote 0";
        case IRIS_RM_ENTER: return "DVD Remote Enter";
        case IRIS_RM_CLEAR: return "DVD Remote Clear";
        case IRIS_RM_RETURN: return "DVD Remote Return";
        case IRIS_RM_TITLE: return "DVD Remote Title";
        case IRIS_RM_MENU: return "DVD Remote Menu";
        case IRIS_RM_TIME: return "DVD Remote Time";
        case IRIS_RM_ATOB: return "DVD Remote A-B";
        case IRIS_RM_REPEAT: return "DVD Remote Repeat";
        case IRIS_RM_SHUFFLE: return "DVD Remote Shuffle";
        case IRIS_RM_PROGRAM: return "DVD Remote Program";
        case IRIS_RM_PREV: return "DVD Remote Previous";
        case IRIS_RM_NEXT: return "DVD Remote Next";
        case IRIS_RM_PLAY: return "DVD Remote Play";
        case IRIS_RM_SCAN_BACK: return "DVD Remote Scan Back";
        case IRIS_RM_SCAN_FORW: return "DVD Remote Scan Forward";
        case IRIS_RM_STOP: return "DVD Remote Stop";
        case IRIS_RM_PAUSE: return "DVD Remote Pause";
        case IRIS_RM_DISPLAY: return "DVD Remote Display";
        case IRIS_RM_SLOW_BACK: return "DVD Remote Slow Back";
        case IRIS_RM_SLOW_FORW: return "DVD Remote Slow Forward";
        case IRIS_RM_SUBTITLE: return "DVD Remote Subtitle";
        case IRIS_RM_AUDIO: return "DVD Remote Audio";
        case IRIS_RM_ANGLE: return "DVD Remote Angle";
        case IRIS_RM_UP: return "DVD Remote Up";
        case IRIS_RM_DOWN: return "DVD Remote Down";
        case IRIS_RM_LEFT: return "DVD Remote Left";
        case IRIS_RM_RIGHT: return "DVD Remote Right";
        case IRIS_RM_SELECT: return "DVD Remote Select";
        case IRIS_RM_START: return "DVD Remote Start";
        case IRIS_RM_L1: return "DVD Remote L1";
        case IRIS_RM_R1: return "DVD Remote R1";
        case IRIS_RM_L2: return "DVD Remote L2";
        case IRIS_RM_R2: return "DVD Remote R2";
        case IRIS_RM_L3: return "DVD Remote L3";
        case IRIS_RM_R3: return "DVD Remote R3";
        case IRIS_RM_TRIANGLE: return "DVD Remote Triangle";
        case IRIS_RM_CIRCLE: return "DVD Remote Circle";
        case IRIS_RM_CROSS: return "DVD Remote Cross";
        case IRIS_RM_SQUARE: return "DVD Remote Square";
        case IRIS_RM_EJECT: return "DVD Remote Eject";
        case IRIS_RM_RESET: return "DVD Remote Reset";
        case IRIS_RM_POWER: return "DVD Remote Power";
        case IRIS_RM_HOME: return "DVD Remote Home (PSX)";
        case IRIS_RM_G_GUIDE: return "DVD Remote G-Guide (PSX)";
        case IRIS_RM_QUIT_GAME: return "DVD Remote Quit Game (PSX)";
        case IRIS_RM_REC_MODE: return "DVD Remote Recording Mode (PSX)";
        case IRIS_RM_REC_START: return "DVD Remote Record (PSX)";
        case IRIS_RM_REC_PAUSE: return "DVD Remote Record Pause (PSX)";
        case IRIS_RM_REC_STOP: return "DVD Remote Record Stop (PSX)";
        case IRIS_RM_DELETE: return "DVD Remote Delete (PSX)";
        case IRIS_INPUT_ACTION_MAX: break;
    }

    return "";
}

std::string get_event_name(const InputEvent& event) {
    std::string name;

    switch (event.type) {
        case EventType::KEYBOARD: {
            SDL_Keycode keycode = static_cast<SDL_Keycode>(event.id);

            name = SDL_GetKeyName(keycode & 0xf0000fff);

            // Append modifier names
            if ((keycode >> 12) & SDL_KMOD_LSHIFT) name = "Left Shift + " + name;
            if ((keycode >> 12) & SDL_KMOD_RSHIFT) name = "Right Shift + " + name;
            if ((keycode >> 12) & SDL_KMOD_LCTRL) name = "Left Ctrl + " + name;
            if ((keycode >> 12) & SDL_KMOD_RCTRL) name = "Right Ctrl + " + name;
            if ((keycode >> 12) & SDL_KMOD_LALT) name = "Left Alt + " + name;
            if ((keycode >> 12) & SDL_KMOD_RALT) name = "Right Alt + " + name;
        } break;

        case EventType::GAMEPAD_BUTTON: {
            SDL_GamepadButton button = static_cast<SDL_GamepadButton>(event.id);

            name = SDL_GetGamepadStringForButton(button);
        } break;

        case EventType::GAMEPAD_AXIS_POS: {
            SDL_GamepadAxis axis = static_cast<SDL_GamepadAxis>(event.id);

            name = SDL_GetGamepadStringForAxis(axis) + std::string("+");
        } break;

        case EventType::GAMEPAD_AXIS_NEG: {
            SDL_GamepadAxis axis = static_cast<SDL_GamepadAxis>(event.id);

            name = SDL_GetGamepadStringForAxis(axis) + std::string("-");
        } break;

        default: {
            name = "unknown";
        } break;
    }

    // Capitalize first letter
    if (!name.empty()) {
        name[0] = std::toupper(name[0]);
    }

    return name;
}

static const char* settings_renderer_names[] = {
    "Null",
    "Software",
    "Software (Threaded)"
};

static const char* settings_aspect_mode_names[] = {
    "Native",
    "Stretch",
    "Stretch (Keep aspect ratio)",
    "Force 4:3 (NTSC)",
    "Force 16:9 (Widescreen)",
    "Force 5:4 (PAL)",
    "Auto"
};

static const char* settings_fullscreen_names[] = {
    "Windowed",
    "Fullscreen (Desktop)",
};

static const char* settings_present_mode_names[] = {
    "Limit to 30 FPS",
    "Limit to 60 FPS",
    "VSync",
    "Uncapped"
};

static const char* settings_frame_pacing_names[] = {
    "Immediate",
    "Steady"
};

static const char* settings_rotation_names[] = {
    "0 degrees",
    "90 degrees",
    "180 degrees",
    "270 degrees"
};

static int settings_fullscreen_flags[] = {
    0,
    SDL_WINDOW_FULLSCREEN
};

enum SettingsPage {
    PAGE_SYSTEM,
    PAGE_PATHS,
    PAGE_LIBRARY,
    PAGE_GRAPHICS,
    PAGE_SHADERS,
    PAGE_INPUT,
    PAGE_MEMORY_CARDS,
    PAGE_USB,
    PAGE_DEVICES,
    PAGE_MISC
};

static const ImVec4 SETTINGS_AMBER = ImVec4(211.0/255.0, 167.0/255.0, 30.0/255.0, 1.0);

// static void restart_note(bool pending) {
//     using namespace ImGui;

//     if (pending) {
//         TextColored(SETTINGS_AMBER, ICON_MS_RESTART_ALT " Restart Iris to apply");
//     } else {
//         TextDisabled(ICON_MS_RESTART_ALT " Requires restart");
//     }
// }

static const char* settings_buttons[] = {
    " " ICON_MS_DEPLOYED_CODE "  System",
    " " ICON_MS_FOLDER "  Paths",
    " " ICON_MS_LIBRARY_BOOKS "  Library",
    " " ICON_MS_MONITOR "  Graphics",
    " " ICON_MS_BRUSH "  Shaders",
    " " ICON_MS_STADIA_CONTROLLER "  Input",
    " " ICON_MS_SD_CARD "  Memory cards",
    " " ICON_MS_USB "  USB",
    " " ICON_MS_HARD_DRIVE "  Devices",
    " " ICON_MS_MORE_HORIZ "  Misc.",
    nullptr
};

static const char* system_names[] = {
    "Auto",
    "Retail (Fat)",
    "Retail (Slim)",
    "PSX DESR",
    "TEST unit (DTL-H)",
    "TOOL unit (DTL-T)",
    "Konami Python",
    "Konami Python 2",
    "Namco System 147",
    "Namco System 148",
    "Namco System 246",
    "Namco System 256",
    "Namco System Super 256",
    "WEGA HVX",
    "Koala.station"
};

static const char* mechacon_model_names[] = {
    "SPC970",
    "Dragon"
};

static int mac_address_callback(ImGuiInputTextCallbackData* data) {
    char hex[13];
    int hexlen = 0;
    int hex_before_cursor = 0;

    for (int i = 0; i < data->BufTextLen && hexlen < 12; i++) {
        if (!isxdigit((unsigned char)data->Buf[i]))
            continue;

        if (i < data->CursorPos)
            hex_before_cursor++;

        hex[hexlen++] = (char)toupper((unsigned char)data->Buf[i]);
    }

    hex[hexlen] = '\0';

    char formatted[18];
    int len = 0;
    int cursor = 0;

    for (int i = 0; i < hexlen; i++) {
        if (i && (i % 2) == 0)
            formatted[len++] = ':';

        if (i == hex_before_cursor)
            cursor = len;

        formatted[len++] = hex[i];
    }

    formatted[len] = '\0';

    if (hex_before_cursor >= hexlen)
        cursor = len;

    if (strcmp(formatted, data->Buf) != 0) {
        data->DeleteChars(0, data->BufTextLen);
        data->InsertChars(0, formatted);
        data->CursorPos = cursor;
        data->SelectionStart = data->SelectionEnd = cursor;
    }

    return 0;
}

static void mg_key_input(Instance* iris, const char* label, const char* id, std::string& path) {
    using namespace ImGui;

    Text("%s", label);

    SetNextItemWidth(400.0);

    InputText(id, &path);

    SameLine();

    PushID(id);

    if (Button(ICON_MS_MORE_HORIZ)) {
        audio::mute(iris);

        auto f = pfd::open_file("Select " + std::string(label), path, {
            "Key files (*.bin)", "*.bin",
            "All Files (*.*)", "*"
        });

        while (!f.ready());

        audio::unmute(iris);

        if (!f.result().empty())
            path = f.result()[0];
    }

    SameLine();

    if (Button(ICON_MS_CLOSE))
        path = "";

    PopID();
}

static void show_tweak_combo(const char* id, int* value, bool resolved) {
    using namespace ImGui;

    static const char* names[] = {
        "Auto",
        "Enabled",
        "Disabled"
    };

    std::string preview = names[*value];

    if (*value == TWEAK_AUTO) {
        preview += resolved ? " (Enabled)" : " (Disabled)";
    }

    if (BeginCombo(id, preview.c_str())) {
        for (int i = 0; i < IM_ARRAYSIZE(names); i++) {
            if (imgui::Selectable(names[i], i == *value)) {
                *value = i;
            }
        }

        EndCombo();
    }
}

static void show_system_settings(Instance* iris, Settings& draft) {
    using namespace ImGui;

    Text("Model");

    SetNextItemWidth(300);

    if (BeginCombo("##combo", system_names[draft.system.model])) {
        for (int i = 0; i < IM_ARRAYSIZE(system_names); i++) {
            if (imgui::Selectable(system_names[i], i == draft.system.model)) {
                draft.system.model = i;
            }
        }

        EndCombo();
    }

    if (BeginTable("##specs-table", 2, ImGuiTableFlags_SizingFixedSame)) {
        TableNextRow();

        if (draft.system.model == 0) {
            TableSetColumnIndex(0);
            TextDisabled("Detected system");
            TableSetColumnIndex(1);
            Text("%s", system_names[iris->ps2->detected_system]);
            TableNextRow();
        }

        TableSetColumnIndex(0);
        TextDisabled("Main RAM");
        TableSetColumnIndex(1);
        Text("%zu MB", iris->ps2->ee_ram->size / (1024 * 1024));

        TableNextRow();
        TableSetColumnIndex(0);
        TextDisabled("IOP RAM");
        TableSetColumnIndex(1);
        Text("%zu MB", iris->ps2->iop_ram->size / (1024 * 1024));

        TableNextRow();
        TableSetColumnIndex(0);
        TextDisabled("MechaCon Model");
        TableSetColumnIndex(1);
        Text("%s", mechacon_model_names[iris->ps2->cdvd->mechacon_model]);

        EndTable();
    }

    Text("\nVideo mode");

    static const char* video_mode_names[] = {
        "NTSC",
        "PAL",
        "Auto"
    };

    static const int video_mode_order[] = {
        gs::VIDEO_MODE_AUTO,
        gs::VIDEO_MODE_NTSC,
        gs::VIDEO_MODE_PAL
    };

    SetNextItemWidth(300);

    if (BeginCombo("##videomode", video_mode_names[draft.system.video_mode])) {
        for (int mode : video_mode_order) {
            if (imgui::Selectable(video_mode_names[mode], draft.system.video_mode == mode)) {
                draft.system.video_mode = mode;
            }
        }

        EndCombo();
    }

    if (draft.system.video_mode == gs::VIDEO_MODE_AUTO) {
        if (BeginTable("##mode-table", 2, ImGuiTableFlags_SizingFixedSame)) {
            TableNextRow();

            TableSetColumnIndex(0);
            TextDisabled("Detected mode");
            TableSetColumnIndex(1);
            Text("%s", video_mode_names[gs::get_video_mode(iris->ps2->gs)]);

            EndTable();
        }
    }

    Text("\nTimescale");

    char buf[16];

    snprintf(buf, 16, "%dx", draft.system.timescale);

    SetNextItemWidth(300);

    if (BeginCombo("##timescale", buf)) {
        for (int i = 0; i < 9; i++) {
            char buf[16]; snprintf(buf, 16, "%dx", 1 << i);

            if (imgui::Selectable(buf, draft.system.timescale == (1 << i))) {
                draft.system.timescale = (1 << i);
            }
        }

        EndCombo();
    }

    auto print_freq = [&draft](const char* label, double freq) {
        TableNextRow();

        TableSetColumnIndex(0);
        TextDisabled("%s", label);
        TableSetColumnIndex(1);

        double f = freq / (double)draft.system.timescale;

        if (f <= 1.0) {
            Text("%.3f KHz", f * 1000.0);
        } else if (f >= 1000.0) {
            Text("%.3f GHz", f / 1000.0);
        } else {
            Text("%.3f MHz", f);
        }
    };

    if (BeginTable("##effective-clock", 2, ImGuiTableFlags_SizingFixedSame)) {
        print_freq("EE clock", 294.9121); // in MHz
        print_freq("IOP clock", 36.8641);

        EndTable();
    }

    imgui::section(iris, "Network");

    PushStyleVarY(ImGuiStyleVar_FramePadding, 2.0F);

    Checkbox("Enable networking", &draft.network.slirp.enabled);

    PopStyleVar();

    SameLine();
    TextDisabled("%s", slirp::running() ? "(running)" : "(stopped)");

    BeginDisabled(!draft.network.slirp.enabled);

    Spacing();

    slirp::Validation validation = slirp::validate(draft.network.slirp);

    auto ip_input = [&](const char* label, const char* id, std::string& value, int field) {
        TableNextRow();

        bool ok = !(validation.fields & field);

        TableSetColumnIndex(0);
        AlignTextToFramePadding();
        Text("%s", label);

        PushFont(iris->ui.font_code);
        SetNextItemWidth((CalcTextSize("000.000.000.000").x + GetStyle().FramePadding.x) * 2.0f);

        if (!ok) {
            PushStyleColor(ImGuiCol_Text, IM_COL32(230, 90, 90, 255));
        }

        TableSetColumnIndex(1);
        InputTextWithHint(id, "0.0.0.0", &value, ImGuiInputTextFlags_CharsDecimal);

        if (!ok) {
            PopStyleColor();
        }

        PopFont();
    };

    if (BeginTable("##network-table", 2, ImGuiTableFlags_SizingFixedFit)) {
        TableNextRow();
        TableSetColumnIndex(0);
        AlignTextToFramePadding();
        Text("MAC Address");

        static char mac_address[18];
        static bool mac_editing = false;

        if (!mac_editing) {
            snprintf(mac_address, sizeof(mac_address), "%02X:%02X:%02X:%02X:%02X:%02X",
                     draft.network.mac_address[0], draft.network.mac_address[1], draft.network.mac_address[2],
                     draft.network.mac_address[3], draft.network.mac_address[4], draft.network.mac_address[5]);
        }

        TableSetColumnIndex(1);

        PushFont(iris->ui.font_code);
        SetNextItemWidth((CalcTextSize("000.000.000.000").x + GetStyle().FramePadding.x) * 2.0f);

        if (InputTextWithHint("##macaddress", "00:00:00:00:00:00", mac_address, IM_ARRAYSIZE(mac_address), ImGuiInputTextFlags_CallbackEdit, mac_address_callback)) {
            sscanf(mac_address, "%02hhX:%02hhX:%02hhX:%02hhX:%02hhX:%02hhX",
                   &draft.network.mac_address[0], &draft.network.mac_address[1], &draft.network.mac_address[2],
                   &draft.network.mac_address[3], &draft.network.mac_address[4], &draft.network.mac_address[5]);
        }

        mac_editing = IsItemActive();

        PopFont();

        SameLine();

        if (Button(ICON_MS_REFRESH "##macaddress")) {
            static std::mt19937 rng(std::random_device{}() ^ (unsigned)(GetTime() * 1e6));

            std::uniform_int_distribution<int> byte(0, 255);

            for (int i = 0; i < 6; i++)
                draft.network.mac_address[i] = (uint8_t)byte(rng);

            // Locally administered, unicast
            draft.network.mac_address[0] = (draft.network.mac_address[0] & 0xFC) | 0x02;
        }

        ip_input("Network",    "##network", draft.network.slirp.network, slirp::FIELD_NETWORK);
        ip_input("Netmask",    "##netmask", draft.network.slirp.netmask, slirp::FIELD_NETMASK);
        ip_input("Gateway",    "##gateway", draft.network.slirp.gateway, slirp::FIELD_GATEWAY);
        ip_input("DHCP start", "##dhcp_start", draft.network.slirp.dhcp_start, slirp::FIELD_DHCP_START);
        ip_input("DNS server", "##nameserver", draft.network.slirp.nameserver, slirp::FIELD_NAMESERVER);

        EndTable();
    }

    if (validation.reason) {
        TextColored(ImVec4(230.0/255.0, 90.0/255.0, 90.0/255.0, 1.0), ICON_MS_ERROR " %s", validation.reason);

        Spacing();
    }

    if (Button("Restore defaults##slirp")) {
        bool enabled = draft.network.slirp.enabled;

        draft.network.slirp = slirp::Config();
        draft.network.slirp.enabled = enabled;
    }

    EndDisabled();

    imgui::section(iris, "Logging");

    PushStyleVarY(ImGuiStyleVar_FramePadding, 2.0F);

    Checkbox("Log to system console", &draft.logging.to_console);
    Checkbox("Log to file", &draft.logging.to_file);

    PopStyleVar();

    BeginDisabled(!draft.logging.to_file);

    Text("Log file");

    SetNextItemWidth(400.0);

    InputText("##logpath", &draft.logging.path);

    SameLine();

    if (Button(ICON_MS_MORE_HORIZ "##logpath")) {
        audio::mute(iris);

        auto f = pfd::save_file("Select log file", draft.logging.path, {
            "Log files (*.log)", "*.log",
            "All Files (*.*)", "*"
        });

        while (!f.ready());

        audio::unmute(iris);

        if (!f.result().empty()) {
            draft.logging.path = f.result();
        }
    }

    EndDisabled();

    imgui::section(iris, "Misc.");

    PushStyleVarY(ImGuiStyleVar_FramePadding, 2.0F);

    Checkbox("Start games automatically", &draft.system.autostart);
    Checkbox("Skip FMVs", &draft.system.skip_fmv);
    Checkbox("Keep arcade files extracted from archives", &draft.arcade.cache_files);
    SetItemTooltip("Loads archived arcade games faster, at the cost of keeping a second copy of their files");
    Checkbox("Fastboot System 246/256 games", &draft.arcade.dongle_boot);
    SetItemTooltip("Runs the game's boot program straight off the dongle instead of booting it through the board BIOS");
    Checkbox("Pipeline frames", &draft.system.frame_pipelining);

    PopStyleVar();

    imgui::section(iris, "Compatibility");

    Text("Emulate EE MMU");

    SetNextItemWidth(300);

    show_tweak_combo("##mmu", &draft.system.emulate_mmu, patches::resolve_mmu(iris, draft.system));

    SetItemTooltip("Translates virtual to physical addresses and raises exceptions on invalid accesses");

    Text("\nSynchronous SPU2");

    SetNextItemWidth(300);

    show_tweak_combo("##spu2sync", &draft.system.spu2_sync, patches::resolve_spu2_sync(iris, draft.system));

    SetItemTooltip("Mixes SPU2 voices on the emulation thread");

    imgui::section(iris, "Patches");

    PushStyleVarY(ImGuiStyleVar_FramePadding, 2.0F);

    Checkbox("Enable patches", &draft.system.enable_patches);
    SetItemTooltip("Some games require patches in order to run (e.g. Dead or Alive 2)");

    Checkbox("Use game-specific tweaks", &draft.system.enable_tweaks);
    SetItemTooltip("Applies specific settings for games that need them to run");

    BeginDisabled(!draft.system.enable_patches && !draft.system.enable_tweaks);

    Checkbox("Apply patches and game settings when inserting discs", &draft.system.apply_patches_on_insert);

    PopStyleVar();

    EndDisabled();

    imgui::section(iris, "Modchip");

    PushStyleVarY(ImGuiStyleVar_FramePadding, 2.0F);

    Checkbox(" Enable modchip", &draft.modchip.enabled);

    SameLine();

    SeparatorEx(ImGuiSeparatorFlags_Vertical);

    SameLine();

    AlignTextToFramePadding();

    if (modchip::is_enabled(iris->ps2->modchip)) {
        imgui::badge(ICON_MS_CHECK "  Enabled", imgui::BADGE_GREEN);
    } else {
        imgui::badge(ICON_MS_INFO "  Disabled", imgui::BADGE_AMBER);
    }

    PopStyleVar();

    TextDisabled(ICON_MS_WARNING " Anything other than Modbo flash dumps will likely not work.");
    TextDisabled("Please open an issue (Help > Report an issue) if your dump doesn't work.");

    Spacing();

    BeginDisabled(!draft.modchip.enabled);

    SetNextItemWidth(300);

    imgui::text_input("##modchip_flash", &draft.modchip.flash_path, "e.g. MODBO50.BIN");

    SameLine();

    if (Button(ICON_MS_FOLDER "##rom0")) {
        audio::mute(iris);

        auto f = pfd::open_file("Select Modchip Flash image file", "", {
            "BIOS dumps (*.bin; *.rom0)", "*.bin *.rom0",
            "All Files (*.*)", "*"
        });

        while (!f.ready());

        audio::unmute(iris);

        if (f.result().size()) {
            draft.modchip.flash_path = f.result().at(0);
        }
    }

    EndDisabled();

    imgui::section(iris, "DIP Switches");

    Text("System 246/256 (SW1)");

    PushStyleVarY(ImGuiStyleVar_FramePadding, 2.0F);

    Checkbox("RGB level 0.7Vp-p", &draft.arcade.rgb_level);
    Checkbox("31kHz output", &draft.arcade.monitor_frequency);
    Checkbox("Separate sync", &draft.arcade.video_sync);

    PopStyleVar();
}

static const char* internal_resolution_names[] = {
    "1x (Native)",
    "2x",
    "4x"
};

static const char* color_depth_names[] = {
    "Accurate",
    "No dithering",
    "Force 32-bit"
};

static void show_hardware_renderer_settings(Instance* iris, Settings& draft) {
    using namespace ImGui;

    Text("Internal resolution");

    int internal_resolution = std::clamp(draft.graphics.hardware.internal_resolution, 0, IM_ARRAYSIZE(internal_resolution_names) - 1);

    SetNextItemWidth(300);

    if (BeginCombo("##internalresolution", internal_resolution_names[internal_resolution])) {
        for (int i = 0; i < IM_ARRAYSIZE(internal_resolution_names); i++) {
            if (imgui::Selectable(internal_resolution_names[i], internal_resolution == i)) {
                draft.graphics.hardware.internal_resolution = i;

                if (i != 0) {
                    draft.graphics.hardware.force_progressive = true;
                }
            }
        }

        EndCombo();
    }

    PushStyleVarY(ImGuiStyleVar_FramePadding, 2.0F);

    bool max_resolution = internal_resolution == IM_ARRAYSIZE(internal_resolution_names) - 1;
    bool ssaa = draft.graphics.hardware.ssaa && !max_resolution;

    BeginDisabled(max_resolution);

    if (Checkbox(" SSAA", &ssaa)) {
        draft.graphics.hardware.ssaa = ssaa;
    }

    EndDisabled();

    BeginDisabled(internal_resolution == 0 && !ssaa);

    Checkbox(" Upscale 2D elements", &draft.graphics.hardware.upscale_2d);

    EndDisabled();
    PopStyleVar();

    Text("Color depth");

    int color_depth = std::clamp(draft.graphics.hardware.color_depth, 0, IM_ARRAYSIZE(color_depth_names) - 1);

    SetNextItemWidth(300);

    if (BeginCombo("##colordepth", color_depth_names[color_depth])) {
        for (int i = 0; i < IM_ARRAYSIZE(color_depth_names); i++) {
            if (imgui::Selectable(color_depth_names[i], color_depth == i)) {
                draft.graphics.hardware.color_depth = i;
            }
        }

        EndCombo();
    }

    PushStyleVarY(ImGuiStyleVar_FramePadding, 2.0F);

    // BeginDisabled(draft.graphics.hardware.super_sampling != 0);
    Checkbox(" Force progressive scan", &draft.graphics.hardware.force_progressive);
    // EndDisabled();

    Checkbox(" Overscan", &draft.graphics.hardware.overscan);
    PopStyleVar();

    imgui::section(iris, "Analog Video");
    PushStyleVarY(ImGuiStyleVar_FramePadding, 2.0F);
    Checkbox(" Enable", &draft.graphics.hardware.enable_analog_video);
    PopStyleVar();

    Text("Video standard");

    static const char* video_standard_names[] = {
        "NTSC",
        "PAL",
        "Auto"
    };

    static const int video_standard_order[] = {
        gs::VIDEO_MODE_AUTO,
        gs::VIDEO_MODE_NTSC,
        gs::VIDEO_MODE_PAL
    };

    SetNextItemWidth(300);

    if (BeginCombo("##videostandard", video_standard_names[draft.graphics.hardware.analog_system])) {
        for (int i : video_standard_order) {
            if (imgui::Selectable(video_standard_names[i], draft.graphics.hardware.analog_system == i)) {
                draft.graphics.hardware.analog_system = i;
            }
        }
        EndCombo();
    }

    Text("Cable type");

    static const char* cable_type_names[] = {
        "Composite",
        "S-Video",
        "Component"
    };

    SetNextItemWidth(300);

    if (BeginCombo("##cabletype", cable_type_names[draft.graphics.hardware.analog_cable])) {
        for (int i = 0; i < IM_ARRAYSIZE(cable_type_names); i++) {
            if (imgui::Selectable(cable_type_names[i], draft.graphics.hardware.analog_cable == i)) {
                draft.graphics.hardware.analog_cable = i;
            }
        }
        EndCombo();
    }

    Text("Decode filter");

    static const char* decode_filter_names[] = {
        "Notch",
        "3-line Comb",
        "3-line Comb + Notch"
    };

    int decode_filter_index = 0;

    if (draft.graphics.hardware.line_comb) {
        decode_filter_index = 1;

        if (!draft.graphics.hardware.skip_notch) {
            decode_filter_index = 2;
        }
    } else {
        decode_filter_index = 0;
    }

    SetNextItemWidth(300);

    if (BeginCombo("##decodefilter", decode_filter_names[decode_filter_index])) {
        for (int i = 0; i < IM_ARRAYSIZE(decode_filter_names); i++) {
            if (imgui::Selectable(decode_filter_names[i], decode_filter_index == i)) {
                switch (i) {
                    case 0: {
                        draft.graphics.hardware.line_comb = false;
                        draft.graphics.hardware.skip_notch = false;
                    } break;

                    case 1: {
                        draft.graphics.hardware.line_comb = true;
                        draft.graphics.hardware.skip_notch = true;
                    } break;

                    case 2: {
                        draft.graphics.hardware.line_comb = true;
                        draft.graphics.hardware.skip_notch = false;
                    } break;
                }
            }
        }

        EndCombo();
    }

    imgui::section(iris, "Advanced");

    PushStyleVarY(ImGuiStyleVar_FramePadding, 2.0F);
    Checkbox(" CRTC Offsets", &draft.graphics.hardware.crtc_offsets);

    Checkbox(" Disable Mipmaps", &draft.graphics.hardware.disable_mipmaps);

    Checkbox(" Unsynced Readbacks", &draft.graphics.hardware.unsynced_readbacks);

    Checkbox(" Backbuffer Promotion", &draft.graphics.hardware.backbuffer_promotion);

    Checkbox(" Allow Blend Demote", &draft.graphics.hardware.allow_blend_demote);

    Checkbox(" Invert Fields", &draft.graphics.hardware.invert_fields);
    PopStyleVar();
}

static void show_graphics_settings(Instance* iris, Settings& draft) {
    using namespace ImGui;

    static const char* settings_renderer_names[] = {
        "Null",
        "Software",
        "Hardware"
    };

    Text("Renderer");

    SetNextItemWidth(300);

    if (BeginCombo("##renderer", settings_renderer_names[draft.graphics.renderer_backend], ImGuiComboFlags_HeightSmall)) {
        for (int i = 0; i < 3; i++) {
            BeginDisabled(i == gs::renderer::BACKEND_SOFTWARE || iris->ui.loading_file_active);

            if (imgui::Selectable(settings_renderer_names[i], i == draft.graphics.renderer_backend)) {
                draft.graphics.renderer_backend = i;
            }

            EndDisabled();
        }

        EndCombo();
    }

    Text("Aspect mode");

    SetNextItemWidth(300);

    if (BeginCombo("##aspectmode", settings_aspect_mode_names[draft.graphics.aspect_mode])) {
        for (int i = 0; i < 7; i++) {
            if (imgui::Selectable(settings_aspect_mode_names[i], draft.graphics.aspect_mode == i)) {
                draft.graphics.aspect_mode = i;
            }
        }

        EndCombo();
    }

    BeginDisabled(
        draft.graphics.aspect_mode == render::AUTO ||
        draft.graphics.aspect_mode == render::STRETCH ||
        draft.graphics.aspect_mode == render::STRETCH_KEEP
    );

    Text("Scale");

    char buf[16]; snprintf(buf, 16, "%.1fx", (float)draft.graphics.scale);

    SetNextItemWidth(300);

    if (BeginCombo("##scale", buf, ImGuiComboFlags_HeightSmall)) {
        for (int i = 2; i <= 6; i++) {
            snprintf(buf, 16, "%.1fx", (float)i * 0.5f);

            if (imgui::Selectable(buf, ((float)i * 0.5f) == draft.graphics.scale)) {
                draft.graphics.scale = (float)i * 0.5f;
            }
        }

        EndCombo();
    }

    EndDisabled();

    Text("Scaling");

    const char* filter_names[] = {
        "Nearest",
        "Bilinear",
        "Bilinear (FSR)",
        "Cubic"
    };

    SetNextItemWidth(300);

    if (BeginCombo("##scalingfilter", filter_names[draft.graphics.filter])) {
        for (int i = 0; i < 4; i++) {
            BeginDisabled(i == render::CUBIC && !iris->vk.cubic_supported);
            if (imgui::Selectable(filter_names[i], draft.graphics.filter == i)) {
                draft.graphics.filter = i;
            }
            EndDisabled();
        }

        EndCombo();
    }

    const int normalized_angle = ((draft.graphics.angle % 360) + 360) % 360;
    const int rotation_index = normalized_angle / 90;

    Text("Rotation");

    SetNextItemWidth(300);

    if (BeginCombo("##rotation", settings_rotation_names[rotation_index])) {
        for (int i = 0; i < 4; i++) {
            if (imgui::Selectable(settings_rotation_names[i], rotation_index == i)) {
                draft.graphics.angle = i * 90;
            }
        }

        EndCombo();
    }

    Text("Window mode");

    SetNextItemWidth(300);

    if (BeginCombo("##windowmode", settings_fullscreen_names[draft.graphics.fullscreen])) {
        for (int i = 0; i < 2; i++) {
            if (imgui::Selectable(settings_fullscreen_names[i], draft.graphics.fullscreen == i)) {
                draft.graphics.fullscreen = i;
            }
        }

        EndCombo();
    }

    imgui::section(iris, "Misc.");

    Text("Present mode");

    SetNextItemWidth(300);

    if (BeginCombo("##presentmode", settings_present_mode_names[draft.graphics.present_mode])) {
        for (int i = 0; i < IM_ARRAYSIZE(settings_present_mode_names); i++) {
            if (imgui::Selectable(settings_present_mode_names[i], draft.graphics.present_mode == i)) {
                draft.graphics.present_mode = i;
            }
        }

        EndCombo();
    }

    BeginDisabled(draft.graphics.present_mode != render::FPS_30 && draft.graphics.present_mode != render::FPS_60);

    Text("Frame pacing");

    SetNextItemWidth(300);

    if (BeginCombo("##framepacing", settings_frame_pacing_names[draft.graphics.frame_pacing])) {
        for (int i = 0; i < IM_ARRAYSIZE(settings_frame_pacing_names); i++) {
            if (imgui::Selectable(settings_frame_pacing_names[i], draft.graphics.frame_pacing == i)) {
                draft.graphics.frame_pacing = i;
            }
        }

        EndCombo();
    }

    EndDisabled();

    PushStyleVarY(ImGuiStyleVar_FramePadding, 2.0F);
    Checkbox(" Integer scaling", &draft.graphics.integer_scaling);
    Checkbox(" Flip horizontally", &draft.graphics.flip_x);
    Checkbox(" Flip vertically", &draft.graphics.flip_y);
    Checkbox(" Remember window size", &draft.graphics.remember_window_size);

    Checkbox(" No decorations", &draft.graphics.no_decorations);

    SetItemTooltip("Hides the menu bar and status bar, and paints the background black (F10)");

    PopStyleVar();

    if (draft.graphics.renderer_backend == gs::renderer::BACKEND_HARDWARE) {
        imgui::section(iris, "Renderer settings");

        show_hardware_renderer_settings(iris, draft);
    }

    imgui::section(iris, "Vulkan settings");

    Text("GPU");

    const char* hint;
    const auto& selected_device = iris->vk.vulkan_gpus[iris->vk.vulkan_selected_device_index];

    if (draft.vulkan.physical_device < 0) {
        hint = "Auto";
    } else {
        hint = iris->vk.vulkan_gpus[draft.vulkan.physical_device].name.c_str();
    }

    // SameLine();

    // restart_note(draft.vulkan != iris->applets.settings.startup.vulkan);

    PushStyleVarY(ImGuiStyleVar_ItemSpacing, 5.0F);

    SetNextItemWidth(300);

    if (BeginCombo("##gpu", hint)) {
        if (imgui::Selectable("Auto", draft.vulkan.physical_device < 0)) {
            draft.vulkan.physical_device = -1;
        }

        for (int i = 0; i < iris->vk.vulkan_gpus.size(); i++) {
            const auto& device = iris->vk.vulkan_gpus[i];

            std::string name = device.name;

            if (device.device == selected_device.device) {
                name += " (Current)";
            }

            if (imgui::Selectable(name.c_str(), device.device == selected_device.device)) {
                draft.vulkan.physical_device = i;
            }
        }

        EndCombo();
    }

    PushStyleVarY(ImGuiStyleVar_FramePadding, 2.0F);
    Checkbox(" Enable validation layers", &draft.vulkan.enable_validation_layers);
    PopStyleVar(2);
}

static void detach_controller(Instance* iris, int slot) {
    if (!iris->input.ds[slot] && !iris->input.rm[slot])
        return;

    sio2::detach_device(iris->ps2->sio2, slot);

    iris->input.ds[slot] = nullptr;
    iris->input.rm[slot] = nullptr;
}

void show_controller_slot(Instance* iris, int slot) {
    using namespace ImGui;

    char label[9] = "Slot #";

    label[5] = '1' + slot;

    ImVec4 col = GetStyleColorVec4(iris->input.ds[slot] ? ImGuiCol_Text : ImGuiCol_TextDisabled);

    col.w = 1.0;

    if (BeginChild(label, ImVec2(GetContentRegionAvail().x / 2.0 - 10.0, 0), ImGuiChildFlags_AutoResizeY)) {
        Text("Controller");

        std::string controller_name = "None";

        if (iris->input.ds[slot]) {
            controller_name = "DualShock 2";
        } else if (iris->input.rm[slot]) {
            controller_name = "DVD Remote receiver";
        }

        float avail_width = GetContentRegionAvail().x;

        SetNextItemWidth(avail_width);

        if (BeginCombo("##controller", controller_name.c_str())) {
            if (imgui::Selectable("None")) {
                detach_controller(iris, slot);
            }

            if (imgui::Selectable("DualShock 2")) {
                if (!iris->input.ds[slot]) {
                    detach_controller(iris, slot);

                    iris->input.ds[slot] = dev::ds::attach(iris->logger, iris->ps2->sio2, slot);
                }
            }

            if (imgui::Selectable("DVD Remote receiver")) {
                if (!iris->input.rm[slot]) {
                    detach_controller(iris, slot);

                    iris->input.rm[slot] = dev::rm::attach(iris->logger, iris->ps2->sio2, slot);

                    input::sync_remote(iris);
                }
            }

            EndCombo();
        }
    } EndChild(); SameLine(0.0, 10.0);

    if (BeginChild((std::string(label) + "##icon").c_str(), ImVec2(0, 0), ImGuiChildFlags_AutoResizeY)) {
        BeginDisabled(!iris->input.ds[slot] && !iris->input.rm[slot]);

        float avail_width = GetContentRegionAvail().x;

        Text("Input device");

        std::string name = "None";

        if (!iris->input.input_devices[slot]) {
            name = "None";
        } else if (iris->input.input_devices[slot]->get_type() == 0) {
            name = "Keyboard";
        } else if (iris->input.input_devices[slot]->get_type() == 1) {
            GamepadDevice* gp = static_cast<GamepadDevice*>(iris->input.input_devices[slot]);

            name = SDL_GetGamepadNameForID(gp->get_id());
        }

        SetNextItemWidth(avail_width);

        if (BeginCombo("##devicetype", name.c_str())) {
            if (imgui::Selectable("None")) {
                if (iris->input.input_devices[slot]) {
                    delete iris->input.input_devices[slot];

                    iris->input.input_devices[slot] = nullptr;
                }
            }

            if (imgui::Selectable("Keyboard")) {
                if (iris->input.input_devices[slot]) {
                    delete iris->input.input_devices[slot];

                    iris->input.input_devices[slot] = nullptr;
                }

                iris->input.input_devices[slot] = new KeyboardDevice();
                iris->input.input_devices[slot]->set_slot(slot);

                if (iris->input.input_map[slot] <= 1) {
                    iris->input.input_map[slot] = 0;
                }
            }

            for (auto gamepad : iris->input.gamepads) {
                if (imgui::Selectable(SDL_GetGamepadNameForID(gamepad.first))) {
                    if (iris->input.input_devices[slot]) {
                        delete iris->input.input_devices[slot];

                        iris->input.input_devices[slot] = nullptr;
                    }

                    iris->input.input_devices[slot] = new GamepadDevice(gamepad.first);
                    iris->input.input_devices[slot]->set_slot(slot);

                    if (iris->input.input_map[slot] <= 1) {
                        iris->input.input_map[slot] = 1;
                    }
                }
            }

            EndCombo();
        }

        EndDisabled();
    } EndChild();

    InvisibleButton("##slot0", ImVec2(10, 10));

    Texture* tex = &iris->ui.dualshock2_icon;

    float width = 250.0f;
    float height = (tex->height * width) / tex->width;

    SetCursorPosX((GetContentRegionAvail().x / 2.0) - (width / 2.0));

    Image(
        (ImTextureID)(intptr_t)tex->descriptor_set,
        ImVec2(width, height),
        ImVec2(0, 0), ImVec2(1, 1),
        col,
        ImVec4(0.0, 0.0, 0.0, 0.0)
    );

    InvisibleButton("##pad1", ImVec2(10, 10));

    Text("Mapping");

    SetNextItemWidth(GetContentRegionAvail().x / 2.0 - 10.0);

    Mapping* selected = get_input_mapping(iris, slot);

    if (BeginCombo("##mapping", selected ? selected->name.c_str() : "None")) {
        if (imgui::Selectable("None", selected == nullptr)) {
            iris->input.input_map[slot] = -1;
        }

        int i = 0;

        for (auto& map : iris->settings.input.maps) {
            if (imgui::Selectable(map.name.c_str(), selected == &map)) {
                iris->input.input_map[slot] = i;
            }

            i++;
        }

        EndCombo();
    }
}

bool event_is_mod_key(const InputEvent& event) {
    if (event.type != EventType::KEYBOARD) {
        return false;
    }

    SDL_Keycode keycode = static_cast<SDL_Keycode>(event.id);

    return (keycode & 0xf0000fff) == SDLK_LSHIFT ||
           (keycode & 0xf0000fff) == SDLK_RSHIFT ||
           (keycode & 0xf0000fff) == SDLK_LCTRL ||
           (keycode & 0xf0000fff) == SDLK_RCTRL ||
           (keycode & 0xf0000fff) == SDLK_LALT ||
           (keycode & 0xf0000fff) == SDLK_RALT;
}

static int selected_mapping = 0;
static bool waiting_for_input = false;
static uint64_t mapping_editing = 0;

bool is_mapping_input() {
    return waiting_for_input;
}

static void show_mappings_editor(Instance* iris, Settings& draft) {
    using namespace ImGui;

    Text("Game controller DB");

    SetNextItemWidth(300);

    imgui::text_input("##gcdbinput", &draft.input.gcdb_path, "Not configured (using default)");

    SameLine();

    if (Button(ICON_MS_FOLDER "##gcdbbtn")) {
        audio::mute(iris);

        auto f = pfd::open_file("Select Game controller DB file", "", {
            "Game controller DB (*.txt)", "*.txt",
            "All Files (*.*)", "*"
        });

        while (!f.ready());

        audio::unmute(iris);

        if (f.result().size()) {
            draft.input.gcdb_path = f.result().at(0);
        }
    } SameLine();

    if (Button(ICON_MS_CLEAR "##gcdbclear")) {
        draft.input.gcdb_path = "";
    }

    Text("Mapping");

    SetNextItemWidth(300);

    if (BeginCombo("##mapping", draft.input.maps[selected_mapping].name.c_str())) {
        int i = 0;

        for (auto& map : draft.input.maps) {
            if (imgui::Selectable(map.name.c_str(), selected_mapping == i)) {
                selected_mapping = i;
            }

            i++;
        }

        EndCombo();
    } SameLine();

    if (selected_mapping <= 1) {
        if (Button(ICON_MS_REFRESH " Default")) {
            input::build_default_mapping(draft.input.maps[selected_mapping], selected_mapping);
        }
    }

    SetNextItemWidth(GetContentRegionAvail().x);

    if (BeginTable("##mappingeditor", 2, ImGuiTableFlags_SizingStretchProp)) {
        TableSetupColumn("Input");
        TableSetupColumn("Mapping");

        std::vector<std::pair<uint64_t, InputAction>> elems(
            draft.input.maps[selected_mapping].map.forward_map().begin(),
            draft.input.maps[selected_mapping].map.forward_map().end());

        std::sort(elems.begin(), elems.end(), [](const std::pair<uint64_t, InputAction>& a, const std::pair<uint64_t, InputAction>& b) {
            return a.second < b.second;
        });

        for (auto& entry : elems) {
            TableNextRow();

            std::string key_name = get_input_name(static_cast<InputAction>(entry.second));

            TableSetColumnIndex(0);
            AlignTextToFramePadding();
            Text("%s", key_name.c_str());

            TableSetColumnIndex(1);

            InputEvent event;
            event.u64 = entry.first;

            std::string value_name = get_event_name(event) + "##" + key_name;

            if (waiting_for_input && (mapping_editing == entry.first)) {
                PushStyleColor(ImGuiCol_Text, GetStyleColorVec4(ImGuiCol_TextDisabled));

                if (Button("Press a key or button...", ImVec2(GetContentRegionAvail().x, 0))) {
                    waiting_for_input = false;
                }

                PopStyleColor();

                if (iris->input.last_input_event_read == false && iris->input.last_input_event_value > 0.5f && !event_is_mod_key(iris->input.last_input_event)) {
                    iris->input.last_input_event_read = true;

                    waiting_for_input = false;
                    mapping_editing = 0;

                    auto event = iris->input.last_input_event;
                    auto action = entry.second;

                    // printf("Mapping input event %s (%llu) to action %s (%llu)\n",
                    //     get_event_name(iris->input.last_input_event).c_str(),
                    //     iris->input.last_input_event.u64,
                    //     get_input_name(action),
                    //     static_cast<uint64_t>(entry.second)
                    // );

                    auto* value_ptr = draft.input.maps[selected_mapping].map.get_value(event.u64);

                    if (value_ptr != nullptr) {
                        // Remove previous mapping for this input event
                        auto value = *value_ptr;
                        auto key = *draft.input.maps[selected_mapping].map.get_key(action);

                        // printf("Removing previous mapping of event %s (%llu) to action %s (%llu)\n",
                        //     get_event_name(event).c_str(),
                        //     event.u64,
                        //     get_input_name(value),
                        //     static_cast<uint64_t>(value)
                        // );

                        draft.input.maps[selected_mapping].map.erase_by_key(event.u64);
                        draft.input.maps[selected_mapping].map.erase_by_value(action);
                        draft.input.maps[selected_mapping].map.insert(event.u64, action);
                        draft.input.maps[selected_mapping].map.insert(key, value);
                    } else {
                        draft.input.maps[selected_mapping].map.erase_by_value(action);
                        draft.input.maps[selected_mapping].map.insert(event.u64, action);
                    }
                }
            } else {
                if (Button(value_name.c_str(), ImVec2(GetContentRegionAvail().x, 0))) {
                    iris->input.last_input_event_read = true;
                    waiting_for_input = true;
                    mapping_editing = entry.first;
                }
            }

            // if (IsMouseDoubleClicked(ImGuiMouseButton_Left) && IsItemHovered()) {
            //     iris->input.last_input_event_read = true;
            //     waiting_for_input = true;
            //     mapping_editing = entry.first;
            // }
        }

        EndTable();
    }
}

static const char* const pointer_mode_names[] = {
    "Follow cursor",
    "Grab mouse"
};

static void show_pointer_settings(Instance* iris, Settings& draft) {
    using namespace ImGui;

    int mode = draft.input.arcade_pointer_grab ? 1 : 0;

    Text("Arcade pointer mode");

    SetNextItemWidth(300.0);

    SetNextItemWidth(300);

    if (BeginCombo("##pointermode", pointer_mode_names[mode])) {
        for (int i = 0; i < IM_ARRAYSIZE(pointer_mode_names); i++) {
            if (imgui::Selectable(pointer_mode_names[i], i == mode)) {
                draft.input.arcade_pointer_grab = i == 1;
            }
        }

        EndCombo();
    }

    Spacing();

    Text("Grab sensitivity");

    SetNextItemWidth(300.0);

    SliderFloat("##pointersensitivity", &draft.input.pointer_sensitivity, 0.1f, 4.0f, "%.2fx", ImGuiSliderFlags_AlwaysClamp);
}

static void show_input_settings(Instance* iris, Settings& draft) {
    using namespace ImGui;

    static const char* const tabs[] = { "Slot 1", "Slot 2", "Mappings", "Pointer" };
    static int tab = 0;

    imgui::segmented("##inputtabs", &tab, tabs, IM_ARRAYSIZE(tabs), segment_width(tabs, IM_ARRAYSIZE(tabs)));

    Spacing();

    switch (tab) {
        case 0: show_controller_slot(iris, 0); break;
        case 1: show_controller_slot(iris, 1); break;
        case 2: show_mappings_editor(iris, draft); break;
        case 3: show_pointer_settings(iris, draft); break;
    }
}

void show_usb_port(Instance* iris, int port) {
    using namespace ImGui;

    int current = iris->input.usb_devices[port];
    const char* current_name = usb::device_type_name(current);

    Text("Device");

    SetNextItemWidth(300.0);

    SetNextItemWidth(300);

    if (BeginCombo("##usbdevice", current_name ? current_name : "None")) {
        for (int i = 0; i < usb::USB_DEVICE_TYPE_COUNT; i++) {
            const char* name = usb::device_type_name(i);

            if (imgui::Selectable(name, i == current)) {
                iris->input.usb_devices[port] = i;

                usb::set_port_device(iris->ps2->usb, port, i);
            }
        }

        EndCombo();
    }

    if (iris->input.usb_devices[port] == usb::USB_DEVICE_MSD) {
        std::string& path = iris->input.usb_msd_paths[port];

        Separator();
        Text("Image");

        float spacing = GetStyle().ItemSpacing.x;
        float width = 300.0f;

        ImVec2 size((float)(int)((width - spacing * 3.0f) / 4.0f), 0.0f);
        ImVec2 last(width - (size.x + spacing) * 3.0f, 0.0f);

        SetNextItemWidth(width);

        if (imgui::text_input("##msdimage", &path, "No image (drive empty)"))
            usb::msd_set_image(iris->ps2->usb, port, path.size() ? path.c_str() : nullptr);

        if (Button(ICON_MS_FOLDER "##msdimage", size)) {
            audio::mute(iris);

            auto f = pfd::open_file("Select USB drive image", "", {
                "Disk images (*.img; *.bin; *.iso; *.raw)", "*.img *.bin *.iso *.raw",
                "All Files (*.*)", "*"
            });

            while (!f.ready());

            audio::unmute(iris);

            if (f.result().size()) {
                path = f.result().at(0);

                usb::msd_set_image(iris->ps2->usb, port, path.c_str());
            }
        }

        SetItemTooltip("Select an existing drive image");

        SameLine();

        if (Button(ICON_MS_NOTE_ADD "##msdcreate", size))
            iris->applets.media_tool.open_for_slot(MEDIA_USB_DRIVE, port);

        SetItemTooltip("Create a new drive image");

        SameLine();

        BeginDisabled(path.empty());

        if (Button(ICON_MS_CLEAR "##msdclear", size)) {
            path = "";

            usb::msd_set_image(iris->ps2->usb, port, nullptr);
        }

        EndDisabled();

        SetItemTooltip("Eject this drive image");

        SameLine();

        BeginDisabled(path.empty());

        if (Button(ICON_MS_FOLDER_OPEN "##msdbrowse", last))
            browse_device(iris, FE_DEV_USB, port);

        EndDisabled();

        SetItemTooltip("Browse the files on this drive image");
    }
}

void show_usb_settings(Instance* iris) {
    using namespace ImGui;

    static const char* const tabs[] = { "Port 1", "Port 2" };
    static int tab = 0;

    imgui::segmented("##usbtabs", &tab, tabs, IM_ARRAYSIZE(tabs), segment_width(tabs, IM_ARRAYSIZE(tabs)));

    Spacing();

    show_usb_port(iris, tab);
}

static void show_paths_settings(Instance* iris, Settings& draft) {
    using namespace ImGui;

    Text("BIOS (rom0)");

    if (IsItemHovered()) {
        hovered = true;

        tooltip = ICON_MS_INFO " Select a BIOS file, this is required for the emulator to function properly";
    }

    SetNextItemWidth(300);

    imgui::text_input("##rom0", &draft.paths.bios_path, "e.g. scph10000.bin");
    SameLine();

    if (Button(ICON_MS_FOLDER "##rom0")) {
        audio::mute(iris);

        auto f = pfd::open_file("Select BIOS file", "", {
            "BIOS dumps (*.bin; *.rom0)", "*.bin *.rom0",
            "All Files (*.*)", "*"
        });

        while (!f.ready());

        audio::unmute(iris);

        if (f.result().size()) {
            draft.paths.bios_path = f.result().at(0);
        }
    }

    if (BeginTable("##rom-info", 2, ImGuiTableFlags_SizingFixedFit)) {
        TableNextRow();
        TableSetColumnIndex(0);
        TextDisabled("Model" " ");
        TableSetColumnIndex(1);
        Text("%s", iris->ps2->rom0_info.model);

        TableNextRow();
        TableSetColumnIndex(0);
        TextDisabled("Version" " ");
        TableSetColumnIndex(1);
        Text("%s", iris->ps2->rom0_info.version);

        TableNextRow();
        TableSetColumnIndex(0);
        TextDisabled("Region" " ");
        TableSetColumnIndex(1);
        Text("%s", iris->ps2->rom0_info.region);

        TableNextRow();
        TableSetColumnIndex(0);
        TextDisabled("MD5 hash" " ");
        TableSetColumnIndex(1);
        Text("%s", iris->ps2->rom0_info.md5); SameLine();
        if (SmallButton(ICON_MS_CONTENT_COPY)) {
            SDL_SetClipboardText(iris->ps2->rom0_info.md5);
        }

        EndTable();
    }

    Separator();

    PushStyleVarY(ImGuiStyleVar_FramePadding, 2.0F);
    Checkbox("Auto-detect", &draft.paths.auto_paths);
    PopStyleVar();

    BeginDisabled(draft.paths.auto_paths);

    Text("DVD Player (rom1)");

    SetNextItemWidth(300);

    imgui::text_input("##rom1", &draft.paths.rom1_path, "Not configured");
    SameLine();

    if (Button(ICON_MS_FOLDER "##rom1")) {
        audio::mute(iris);

        auto f = pfd::open_file("Select DVD BIOS file", "", {
            "DVD BIOS dumps (*.bin; *.rom1)", "*.bin *.rom1",
            "All Files (*.*)", "*"
        });

        while (!f.ready());

        audio::unmute(iris);

        if (f.result().size()) {
            draft.paths.rom1_path = f.result().at(0);
        }
    } SameLine();

    if (Button(ICON_MS_CLEAR "##rom1")) {
        draft.paths.rom1_path = "";
    }

    if (iris->settings.paths.rom1_path.size()) {
        if (BeginTable("##rom1-info", 2, ImGuiTableFlags_SizingFixedFit)) {
            TableNextRow();
            TableSetColumnIndex(0);
            TextDisabled("Version" " ");
            TableSetColumnIndex(1);
            Text("%s", iris->ps2->rom1_info.version);

            TableNextRow();
            TableSetColumnIndex(0);
            TextDisabled("MD5 hash" " ");
            TableSetColumnIndex(1);
            Text("%s", iris->ps2->rom1_info.md5); SameLine();
            if (SmallButton(ICON_MS_CONTENT_COPY)) {
                SDL_SetClipboardText(iris->ps2->rom1_info.md5);
            }

            EndTable();
        }

        Separator();
    }

    Text("Chinese extensions (rom2)");

    SetNextItemWidth(300);

    imgui::text_input("##rom2", &draft.paths.rom2_path, "Not configured");
    SameLine();

    if (Button(ICON_MS_FOLDER "##rom2")) {
        audio::mute(iris);

        auto f = pfd::open_file("Select ROM2 file", "", {
            "ROM2 dumps (*.bin; *.rom2)", "*.bin *.rom2",
            "All Files (*.*)", "*"
        });

        while (!f.ready());

        audio::unmute(iris);

        if (f.result().size()) {
            draft.paths.rom2_path = f.result().at(0);
        }
    } SameLine();

    if (Button(ICON_MS_CLEAR "##rom2")) {
        draft.paths.rom2_path = "";
    } 

    Text("EEPROM memory (nvram)");

    SetNextItemWidth(300);

    imgui::text_input("##nvram", &draft.paths.nvram_path, "Not configured");
    SameLine();

    if (Button(ICON_MS_FOLDER "##nvram")) {
        audio::mute(iris);

        auto f = pfd::open_file("Select NVRAM file", "", {
            "NVRAM dumps (*.nvm; *.bin)", "*.nvm *.bin",
            "All Files (*.*)", "*"
        });

        while (!f.ready());

        audio::unmute(iris);

        if (f.result().size()) {
            draft.paths.nvram_path = f.result().at(0);
        }
    } SameLine();

    if (Button(ICON_MS_CLEAR "##nvram")) {
        draft.paths.nvram_path = "";
    }

    EndDisabled();

    Separator();

    Text("Hard Disk Drive (hdd0)");

    SetNextItemWidth(300);
    imgui::text_input("##hdd", &draft.paths.hdd_path, "Not configured");
    SameLine();

    if (Button(ICON_MS_FOLDER "##hdd")) {
        audio::mute(iris);

        auto f = pfd::open_file("Select HDD image file", "", {
            "HDD images (*.isif; *.raw; *.bin)", "*.isif *.raw *.bin",
            "All Files (*.*)", "*"
        });

        while (!f.ready());

        audio::unmute(iris);

        if (f.result().size()) {
            draft.paths.hdd_path = f.result().at(0);
        }
    } SameLine();

    if (Button(ICON_MS_CLEAR "##hdd")) {
        draft.paths.hdd_path = "";
    }

    SameLine();

    if (Button(ICON_MS_FOLDER_OPEN "##hddbrowse"))
        browse_device(iris, FE_DEV_HDD, 0);

    SetItemTooltip("Browse files on the HDD");

    Text("Flash memory (xfrom)");

    SetNextItemWidth(300);

    imgui::text_input("##flash", &draft.paths.flash_path, "Not configured");
    SameLine();

    if (Button(ICON_MS_FOLDER "##flash")) {
        audio::mute(iris);

        auto f = pfd::open_file("Select Flash/XFROM dump file", "", {
            "XFROM dumps (*.bin)", "*.bin",
            "All Files (*.*)", "*"
        });

        while (!f.ready());

        audio::unmute(iris);

        if (f.result().size()) {
            draft.paths.flash_path = f.result().at(0);
        }
    } SameLine();

    if (Button(ICON_MS_CLEAR "##xfrom")) {
        draft.paths.flash_path = "";
    }

    SameLine();

    BeginDisabled(!iris->settings.paths.flash_path.size());

    if (Button(ICON_MS_FOLDER_OPEN "##xfrombrowse"))
        browse_device(iris, FE_DEV_XFROM, 0);

    EndDisabled();

    SetItemTooltip("Browse files on the internal flash");

    imgui::section(iris, "Arcade");

    for (int i = 0; i < emu::ARCADE_BIOS_COUNT; i++) {
        std::string& arcade_buf = draft.paths.arcade_bios_paths[i];

        PushID(i);

        Text("%s", emu::get_arcade_bios_label(i));

        SetNextItemWidth(300);

        imgui::text_input("##arcadebios", &arcade_buf, "No board BIOS selected");

        SameLine();

        if (Button(ICON_MS_FOLDER "##arcadebios")) {
            audio::mute(iris);

            auto f = pfd::open_file("Select board BIOS file", "", {
                "Bootrom dumps (*.bin; *.ic1; *.7d; *.8g)", "*.bin *.ic1 *.7d *.8g",
                "All Files (*.*)", "*"
            });

            while (!f.ready());

            audio::unmute(iris);

            if (f.result().size())
                arcade_buf = f.result().at(0);
        } SameLine();

        if (Button(ICON_MS_CLOSE "##arcadebios"))
            arcade_buf.clear();

        PopID();
    }

    imgui::section(iris, "WEGA HVX");

    for (int i = 0; i < 2; i++) {
        std::string& nand_buf = draft.paths.wega_nand_paths[i];

        PushID(i);

        Text("SF board NAND %d", i + 1);

        SetNextItemWidth(300);

        imgui::text_input("##weganand", &nand_buf, "No NAND dump selected");

        SameLine();

        if (Button(ICON_MS_FOLDER "##weganand")) {
            audio::mute(iris);

            auto f = pfd::open_file("Select SF board NAND dump", "", {
                "NAND dumps (*.bin)", "*.bin",
                "All Files (*.*)", "*"
            });

            while (!f.ready());

            audio::unmute(iris);

            if (f.result().size())
                nand_buf = f.result().at(0);
        } SameLine();

        if (Button(ICON_MS_CLOSE "##weganand"))
            nand_buf.clear();

        PopID();
    }

    BeginDisabled(!iris->ps2->wega_fs);

    if (Button(ICON_MS_FOLDER_OPEN " Export files")) {
        audio::mute(iris);

        auto f = pfd::select_folder("Export SF board files");

        while (!f.ready());

        audio::unmute(iris);

        if (!f.result().empty())
            memfs::dump(iris->ps2->wega_fs, f.result());
    }

    EndDisabled();

    SetItemTooltip("Write the files decoded from the NAND dumps to a folder");

    SameLine();

    if (iris->ps2->wega_fs) {
        TextDisabled("%zu files loaded", memfs::count_files(iris->ps2->wega_fs->root.get()));
    } else {
        TextDisabled("Not loaded");
    }
}

void SettingsWindow::on_init() {
    startup = iris->settings;
}

void SettingsWindow::on_open() {
    base = iris->settings;
    draft = iris->settings;

    reset_prompt.pending = false;
    reset_prompt.deferred = false;
}

static constexpr float FOOTER_BUTTON_MIN_WIDTH = 90.0F;

template <typename T>
static void sync_draft_field(const T& live, T& base, T& draft) {
    if (live == base) return;

    if (draft == base) {
        draft = live;
    }

    base = live;
}

template <typename T>
static void sync_preview_field(const T& live, T& base, T& draft) {
    if (live == draft) return;

    draft = live;
    base = live;
}

template <typename T>
static void commit_field(T& live, T& base, const T& draft) {
    if (draft == base) return;

    live = draft;
    base = draft;
}

template <typename T>
static bool push_field(T& live, const T& draft) {
    if (live == draft) {
        return false;
    }

    live = draft;

    return true;
}

template <typename F>
static void for_each_draft_field(Settings& live, Settings& base, Settings& draft, F&& f) {
    f(live.system.model, base.system.model, draft.system.model);
    f(live.system.video_mode, base.system.video_mode, draft.system.video_mode);
    f(live.system.timescale, base.system.timescale, draft.system.timescale);
    f(live.system.autostart, base.system.autostart, draft.system.autostart);
    f(live.system.skip_fmv, base.system.skip_fmv, draft.system.skip_fmv);
    f(live.system.frame_pipelining, base.system.frame_pipelining, draft.system.frame_pipelining);
    f(live.system.emulate_mmu, base.system.emulate_mmu, draft.system.emulate_mmu);
    f(live.system.spu2_sync, base.system.spu2_sync, draft.system.spu2_sync);
    f(live.system.enable_patches, base.system.enable_patches, draft.system.enable_patches);
    f(live.system.apply_patches_on_insert, base.system.apply_patches_on_insert, draft.system.apply_patches_on_insert);
    f(live.system.enable_tweaks, base.system.enable_tweaks, draft.system.enable_tweaks);

    f(live.network.mac_address, base.network.mac_address, draft.network.mac_address);
    f(live.network.slirp, base.network.slirp, draft.network.slirp);

    f(live.logging.to_console, base.logging.to_console, draft.logging.to_console);
    f(live.logging.to_file, base.logging.to_file, draft.logging.to_file);
    f(live.logging.path, base.logging.path, draft.logging.path);

    f(live.arcade.cache_files, base.arcade.cache_files, draft.arcade.cache_files);
    f(live.arcade.dongle_boot, base.arcade.dongle_boot, draft.arcade.dongle_boot);
    f(live.arcade.rgb_level, base.arcade.rgb_level, draft.arcade.rgb_level);
    f(live.arcade.monitor_frequency, base.arcade.monitor_frequency, draft.arcade.monitor_frequency);
    f(live.arcade.video_sync, base.arcade.video_sync, draft.arcade.video_sync);

    f(live.modchip.enabled, base.modchip.enabled, draft.modchip.enabled);
    f(live.modchip.flash_path, base.modchip.flash_path, draft.modchip.flash_path);

    f(live.magicgate.enabled, base.magicgate.enabled, draft.magicgate.enabled);
    f(live.magicgate.civ_path, base.magicgate.civ_path, draft.magicgate.civ_path);
    f(live.magicgate.cks_path, base.magicgate.cks_path, draft.magicgate.cks_path);
    f(live.magicgate.eks_path, base.magicgate.eks_path, draft.magicgate.eks_path);
    f(live.magicgate.kek_path, base.magicgate.kek_path, draft.magicgate.kek_path);
    f(live.magicgate.kelf_kbit_path, base.magicgate.kelf_kbit_path, draft.magicgate.kelf_kbit_path);
    f(live.magicgate.kelf_kc_path, base.magicgate.kelf_kc_path, draft.magicgate.kelf_kc_path);

    f(live.paths.bios_path, base.paths.bios_path, draft.paths.bios_path);
    f(live.paths.arcade_bios_paths, base.paths.arcade_bios_paths, draft.paths.arcade_bios_paths);
    f(live.paths.rom1_path, base.paths.rom1_path, draft.paths.rom1_path);
    f(live.paths.rom2_path, base.paths.rom2_path, draft.paths.rom2_path);
    f(live.paths.nvram_path, base.paths.nvram_path, draft.paths.nvram_path);
    f(live.paths.flash_path, base.paths.flash_path, draft.paths.flash_path);
    f(live.paths.hdd_path, base.paths.hdd_path, draft.paths.hdd_path);
    f(live.paths.wega_nand_paths, base.paths.wega_nand_paths, draft.paths.wega_nand_paths);
    f(live.paths.auto_paths, base.paths.auto_paths, draft.paths.auto_paths);

    f(live.input.gcdb_path, base.input.gcdb_path, draft.input.gcdb_path);
    f(live.input.pointer_sensitivity, base.input.pointer_sensitivity, draft.input.pointer_sensitivity);
    f(live.input.arcade_pointer_grab, base.input.arcade_pointer_grab, draft.input.arcade_pointer_grab);
    f(live.input.maps, base.input.maps, draft.input.maps);

    f(live.graphics.remember_window_size, base.graphics.remember_window_size, draft.graphics.remember_window_size);

    f(live.vulkan.physical_device, base.vulkan.physical_device, draft.vulkan.physical_device);
    f(live.vulkan.enable_validation_layers, base.vulkan.enable_validation_layers, draft.vulkan.enable_validation_layers);

    f(live.ui.enable_viewports, base.ui.enable_viewports, draft.ui.enable_viewports);
    f(live.ui.confirm_exit, base.ui.confirm_exit, draft.ui.confirm_exit);
    f(live.ui.warn_unknown_files, base.ui.warn_unknown_files, draft.ui.warn_unknown_files);

    f(live.screenshots.format, base.screenshots.format, draft.screenshots.format);
    f(live.screenshots.jpg_quality_mode, base.screenshots.jpg_quality_mode, draft.screenshots.jpg_quality_mode);
    f(live.screenshots.jpg_quality, base.screenshots.jpg_quality, draft.screenshots.jpg_quality);
    f(live.screenshots.mode, base.screenshots.mode, draft.screenshots.mode);
    f(live.screenshots.shader_processing, base.screenshots.shader_processing, draft.screenshots.shader_processing);

    f(live.library.recursive, base.library.recursive, draft.library.recursive);
    f(live.library.show_on_startup, base.library.show_on_startup, draft.library.show_on_startup);
    f(live.library.download_covers, base.library.download_covers, draft.library.download_covers);
    f(live.library.hide_track_files, base.library.hide_track_files, draft.library.hide_track_files);

    f(live.updates.check_on_startup, base.updates.check_on_startup, draft.updates.check_on_startup);

    f(live.devices.host_path, base.devices.host_path, draft.devices.host_path);
    f(live.devices.host_from_elf, base.devices.host_from_elf, draft.devices.host_from_elf);
    f(live.devices.maps, base.devices.maps, draft.devices.maps);
}

template <typename F>
static void for_each_preview_field(Settings& live, Settings& base, Settings& draft, F&& f) {
    f(live.graphics.renderer_backend, base.graphics.renderer_backend, draft.graphics.renderer_backend);
    f(live.graphics.aspect_mode, base.graphics.aspect_mode, draft.graphics.aspect_mode);
    f(live.graphics.scale, base.graphics.scale, draft.graphics.scale);
    f(live.graphics.filter, base.graphics.filter, draft.graphics.filter);
    f(live.graphics.angle, base.graphics.angle, draft.graphics.angle);
    f(live.graphics.fullscreen, base.graphics.fullscreen, draft.graphics.fullscreen);
    f(live.graphics.present_mode, base.graphics.present_mode, draft.graphics.present_mode);
    f(live.graphics.frame_pacing, base.graphics.frame_pacing, draft.graphics.frame_pacing);
    f(live.graphics.integer_scaling, base.graphics.integer_scaling, draft.graphics.integer_scaling);
    f(live.graphics.flip_x, base.graphics.flip_x, draft.graphics.flip_x);
    f(live.graphics.flip_y, base.graphics.flip_y, draft.graphics.flip_y);
    f(live.graphics.no_decorations, base.graphics.no_decorations, draft.graphics.no_decorations);
    f(live.graphics.hardware, base.graphics.hardware, draft.graphics.hardware);

    f(live.shaders.enabled, base.shaders.enabled, draft.shaders.enabled);

    f(live.ui.theme, base.ui.theme, draft.ui.theme);
    f(live.ui.scale, base.ui.scale, draft.ui.scale);
    f(live.ui.background_color, base.ui.background_color, draft.ui.background_color);
    f(live.ui.codeview_color_scheme, base.ui.codeview_color_scheme, draft.ui.codeview_color_scheme);
    f(live.ui.codeview_font_scale, base.ui.codeview_font_scale, draft.ui.codeview_font_scale);
    f(live.ui.codeview_use_theme_background, base.ui.codeview_use_theme_background, draft.ui.codeview_use_theme_background);

#ifdef _WIN32
    f(live.ui.windows_titlebar_style, base.ui.windows_titlebar_style, draft.ui.windows_titlebar_style);
    f(live.ui.windows_enable_borders, base.ui.windows_enable_borders, draft.ui.windows_enable_borders);
#endif

#ifdef IRIS_HAS_DARK_TITLEBAR
    f(live.ui.dark_titlebar, base.ui.dark_titlebar, draft.ui.dark_titlebar);
#endif
}

static void reload_system_files(Instance* iris) {
    if (iris->settings.paths.bios_path.size()) {
        ps2::load_bios(iris->ps2, iris->settings.paths.bios_path.c_str());
    }

    emu::load_rom_files(iris);

    settings::apply_wega(iris);
}

static void apply_changes(Instance* iris, const Settings& previous) {
    const Settings& current = iris->settings;

    if (current.system.model != previous.system.model) {
        ps2::set_system(iris->ps2, current.system.model);
    }

    if (current.system.video_mode != previous.system.video_mode) {
        gs::set_forced_video_mode(iris->ps2->gs, current.system.video_mode);
    }

    if (current.system.timescale != previous.system.timescale) {
        ps2::set_timescale(iris->ps2, current.system.timescale);
    }

    bool tweaks_changed = current.system.emulate_mmu != previous.system.emulate_mmu ||
                          current.system.spu2_sync != previous.system.spu2_sync ||
                          current.system.enable_tweaks != previous.system.enable_tweaks;

    if (tweaks_changed) {
        patches::sync_tweaks(iris);
    }

    if (current.network.mac_address != previous.network.mac_address) {
        ps2::set_mac_address(iris->ps2, current.network.mac_address.data());
    }

    if (current.network.slirp != previous.network.slirp) {
        slirp::restart(iris->ps2->speed->smap, current.network.slirp, &iris->log.slirp);
    }

    if (current.logging != previous.logging) {
        log_apply_settings(iris);
    }

    if (current.arcade != previous.arcade) {
        settings::apply_arcade_dip_switches(iris);
    }

    if (current.modchip != previous.modchip) {
        settings::apply_modchip(iris);
    }

    if (current.magicgate != previous.magicgate) {
        settings::apply_mg_keys(iris);
    }

    if (current.input.gcdb_path != previous.input.gcdb_path) {
        if (current.input.gcdb_path.size()) {
            input::load_db_from_file(iris, current.input.gcdb_path.c_str());
        } else {
            input::load_db_default(iris);
        }
    }

    if (current.devices != previous.devices) {
        settings::apply_device_maps(iris);
    }

    if (current.paths != previous.paths) {
        request_reset(
            "System paths",
            "The BIOS and ROM images are read when the system boots, so the\n"
            "running emulator keeps using the current ones until it resets.",
            [iris]() {
                reload_system_files(iris);
            }
        );
    }
}

void SettingsWindow::preview() {
    Settings& live = iris->settings;

    if (live.graphics.renderer_backend != draft.graphics.renderer_backend) {
        render::switch_backend(iris, draft.graphics.renderer_backend);

        draft.graphics.renderer_backend = live.graphics.renderer_backend;
    }

    push_field(live.graphics.aspect_mode, draft.graphics.aspect_mode);
    push_field(live.graphics.scale, draft.graphics.scale);
    push_field(live.graphics.filter, draft.graphics.filter);
    push_field(live.graphics.angle, draft.graphics.angle);
    push_field(live.graphics.present_mode, draft.graphics.present_mode);
    push_field(live.graphics.frame_pacing, draft.graphics.frame_pacing);
    push_field(live.graphics.integer_scaling, draft.graphics.integer_scaling);
    push_field(live.graphics.flip_x, draft.graphics.flip_x);
    push_field(live.graphics.flip_y, draft.graphics.flip_y);
    push_field(live.shaders.enabled, draft.shaders.enabled);

    if (push_field(live.graphics.fullscreen, draft.graphics.fullscreen)) {
        SDL_SetWindowFullscreen(iris->window, settings_fullscreen_flags[live.graphics.fullscreen]);
    }

    if (push_field(live.graphics.no_decorations, draft.graphics.no_decorations)) {
        SDL_SetWindowSize(iris->window, iris->window_width, iris->window_height + get_menubar_height(iris));
    }

    if (push_field(live.graphics.hardware, draft.graphics.hardware)) {
        render::refresh(iris);
    }

    if (push_field(live.ui.theme, draft.ui.theme)) {
        imgui::set_theme(iris, live.ui.theme);
        platform::apply_settings(iris);

        draft.ui.background_color = live.ui.background_color;
    }

    if (push_field(live.ui.scale, draft.ui.scale)) {
        ImGui::GetStyle().FontScaleMain = live.ui.scale;
    }

    push_field(live.ui.background_color, draft.ui.background_color);

    if (push_field(live.ui.codeview_color_scheme, draft.ui.codeview_color_scheme)) {
        imgui::set_codeview_scheme(iris, live.ui.codeview_color_scheme);
    }

    push_field(live.ui.codeview_font_scale, draft.ui.codeview_font_scale);
    push_field(live.ui.codeview_use_theme_background, draft.ui.codeview_use_theme_background);

    bool platform_changed = false;

#ifdef _WIN32
    platform_changed |= push_field(live.ui.windows_titlebar_style, draft.ui.windows_titlebar_style);
    platform_changed |= push_field(live.ui.windows_enable_borders, draft.ui.windows_enable_borders);
#endif

#ifdef IRIS_HAS_DARK_TITLEBAR
    platform_changed |= push_field(live.ui.dark_titlebar, draft.ui.dark_titlebar);
#endif

    if (platform_changed) {
        platform::apply_settings(iris);
    }
}

bool SettingsWindow::dirty() const {
    return draft != base;
}

bool SettingsWindow::can_apply() const {
    if (!dirty()) return false;

    if (!draft.network.slirp.enabled) {
        return true;
    }

    return slirp::validate(draft.network.slirp).fields == 0;
}

void SettingsWindow::sync_draft() {
    for_each_draft_field(iris->settings, base, draft, [](auto& live, auto& base, auto& draft) {
        sync_draft_field(live, base, draft);
    });

    for_each_preview_field(iris->settings, base, draft, [](auto& live, auto& base, auto& draft) {
        sync_preview_field(live, base, draft);
    });
}

void SettingsWindow::apply() {
    if (!can_apply()) return;

    Settings previous = iris->settings;

    for_each_draft_field(iris->settings, base, draft, [](auto& live, auto& base, auto& draft) {
        commit_field(live, base, draft);
    });

    for_each_preview_field(iris->settings, base, draft, [](auto& live, auto& base, auto& draft) {
        commit_field(live, base, draft);
    });

    apply_changes(iris, previous);

    settings::save(iris);
}

void SettingsWindow::discard() {
    draft = base;

    preview();

    draft.ui.background_color = base.ui.background_color;

    preview();
}

template <typename F>
static void for_each_page_group(int page, const Settings& a, const Settings& b, F&& f) {
    switch (page) {
        case PAGE_SYSTEM: {
            f(a.system, b.system);
            f(a.network, b.network);
            f(a.logging, b.logging);
            f(a.arcade, b.arcade);
            f(a.modchip, b.modchip);
        } break;

        case PAGE_PATHS: {
            f(a.paths, b.paths);
        } break;

        case PAGE_LIBRARY: {
            f(a.library, b.library);
        } break;

        case PAGE_GRAPHICS: {
            f(a.graphics, b.graphics);
            f(a.vulkan, b.vulkan);
        } break;

        case PAGE_SHADERS: {
            f(a.shaders, b.shaders);
        } break;

        case PAGE_INPUT: {
            f(a.input, b.input);
        } break;

        case PAGE_DEVICES: {
            f(a.devices, b.devices);
        } break;

        case PAGE_MISC: {
            f(a.ui, b.ui);
            f(a.screenshots, b.screenshots);
            f(a.magicgate, b.magicgate);
            f(a.updates, b.updates);
        } break;
    }
}

template <typename T>
static bool contains_field(const T& group, const void* field) {
    uintptr_t begin = reinterpret_cast<uintptr_t>(&group);
    uintptr_t address = reinterpret_cast<uintptr_t>(field);

    return address >= begin && address < begin + sizeof(T);
}

bool SettingsWindow::page_dirty(int page) const {
    bool dirty = false;

    for_each_page_group(page, draft, base, [&dirty](const auto& draft, const auto& base) {
        dirty |= draft != base;
    });

    return dirty;
}

std::vector <const char*> SettingsWindow::page_overrides(int page) const {
    std::vector <const char*> options;

    for (const cli::Override& entry : iris->cli.overrides) {
        if (!entry.option[0] || !entry.active()) {
            continue;
        }

        bool on_page = false;

        for_each_page_group(page, iris->settings, iris->settings, [&on_page, &entry](const auto& group, const auto&) {
            on_page |= contains_field(group, entry.field);
        });

        if (!on_page) {
            continue;
        }

        bool listed = std::find_if(options.begin(), options.end(), [&entry](const char* option) {
            return std::strcmp(option, entry.option) == 0;
        }) != options.end();

        if (!listed) {
            options.push_back(entry.option);
        }
    }

    return options;
}

bool SettingsWindow::restart_required() const {
    if (iris->settings.vulkan != startup.vulkan) {
        return true;
    }

    return iris->settings.ui.enable_viewports != startup.ui.enable_viewports;
}

void SettingsWindow::render_override_notice() {
    using namespace ImGui;

    std::vector <const char*> options = page_overrides(selected);

    if (options.empty()) return;

    TextDisabled(ICON_MS_TERMINAL " Some settings on this page were set from the command line");

    if (BeginItemTooltip()) {
        TextUnformatted("These values only last for this session unless you change them here:");

        for (const char* option : options) {
            BulletText("--%s", option);
        }

        EndTooltip();
    }

    Spacing();
}

void SettingsWindow::render_footer(float footer_top) {
    using namespace ImGui;

    const ImGuiStyle& style = GetStyle();
    const ImVec2 window_pos = GetWindowPos();
    const ImVec2 window_size = GetWindowSize();
    const ImVec2 window_end(window_pos.x + window_size.x, window_pos.y + window_size.y);

    ImDrawList* draw_list = GetWindowDrawList();

    PushClipRect(window_pos, window_end, false);

    draw_list->AddRectFilled(
        ImVec2(window_pos.x, footer_top),
        window_end,
        GetColorU32(GetStyleColorVec4(ImGuiCol_TitleBgCollapsed)),
        style.WindowRounding,
        ImDrawFlags_RoundCornersBottom
    );

    draw_list->AddLine(
        ImVec2(window_pos.x, footer_top),
        ImVec2(window_end.x, footer_top),
        GetColorU32(ImGuiCol_Border)
    );

    PopClipRect();

    const float line_start = style.WindowPadding.x;
    const float right_edge = window_size.x - style.WindowPadding.x;

    SetCursorScreenPos(ImVec2(window_pos.x + line_start, footer_top + style.WindowPadding.y));

    if (dirty()) {
        AlignTextToFramePadding();

        if (can_apply()) {
            TextColored(ImVec4(211.0/255.0, 167.0/255.0, 30.0/255.0, 1.0), ICON_MS_FIBER_MANUAL_RECORD " Unsaved changes");
        } else {
            TextColored(ImVec4(230.0/255.0, 90.0/255.0, 90.0/255.0, 1.0), ICON_MS_ERROR " Invalid network settings");
        }

        SameLine();
    } else if (restart_required()) {
        AlignTextToFramePadding();

        TextColored(SETTINGS_AMBER, ICON_MS_RESTART_ALT " Restart Iris to apply some changes");

        SameLine();
    } else if (reset_prompt.deferred) {
        AlignTextToFramePadding();

        TextColored(SETTINGS_AMBER, ICON_MS_SCHEDULE " Some changes apply after a reset");

        SameLine();
    }

    const float label_width = (std::max)(CalcTextSize("Cancel").x, CalcTextSize("Apply").x) + style.FramePadding.x * 2.0F;
    const float button_width = (std::max)(label_width, FOOTER_BUTTON_MIN_WIDTH);
    const ImVec2 button_size(button_width, 0.0F);

    SetCursorPosX((std::max)(right_edge - button_width * 2.0F - style.ItemSpacing.x, GetCursorPosX()));

    if (Button("Cancel", button_size)) {
        discard();

        open = false;
    }

    SameLine();

    BeginDisabled(!can_apply());

    if (Button("Apply", button_size)) {
        apply();
    }

    EndDisabled();
}

void SettingsWindow::draw_close_prompt() {
    using namespace ImGui;

    if (close_prompt_pending) {
        OpenPopup("###closeprompt");

        close_prompt_pending = false;
    }

    ImGuiWindowFlags flags = ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings;

    if (GetIO().ConfigFlags & ImGuiConfigFlags_ViewportsEnable && !GetIO().ConfigViewportsNoDecoration) {
        flags |= ImGuiWindowFlags_NoTitleBar;
    }

    ImGuiWindowClass window_class;

    window_class.ViewportFlagsOverrideSet = ImGuiViewportFlags_NoAutoMerge;

    SetNextWindowClass(&window_class);
    SetNextWindowPos(GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5F, 0.5F));

    if (!BeginPopupModal("Unsaved changes###closeprompt", nullptr, flags)) {
        return;
    }

    PushFont(iris->ui.font_heading);
    TextUnformatted("Apply your changes?");
    PopFont();

    Spacing();

    TextUnformatted("Some settings were changed but not applied.");

    Spacing();
    Separator();
    Spacing();

    BeginDisabled(!can_apply());

    if (Button("Apply")) {
        apply();

        if (!reset_prompt.pending) {
            open = false;
        }

        CloseCurrentPopup();
    }

    EndDisabled();

    SameLine();

    if (Button("Discard")) {
        discard();

        open = false;

        CloseCurrentPopup();
    }

    SameLine();

    if (Button("Keep editing")) {
        CloseCurrentPopup();
    }

    EndPopup();
}

static int format_slot = -1;
static bool format_pending = false;

static void draw_format_prompt(Instance* iris) {
    using namespace ImGui;

    if (format_slot == -1)
        return;

    if (format_pending) {
        OpenPopup("###formatprompt");

        format_pending = false;
    }

    ImGuiWindowFlags flags = ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings;

    if (GetIO().ConfigFlags & ImGuiConfigFlags_ViewportsEnable && !GetIO().ConfigViewportsNoDecoration)
        flags |= ImGuiWindowFlags_NoTitleBar;

    ImGuiWindowClass window_class;

    window_class.ViewportFlagsOverrideSet = ImGuiViewportFlags_NoAutoMerge;

    SetNextWindowClass(&window_class);
    SetNextWindowPos(GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));

    if (!BeginPopupModal("Format memory card###formatprompt", nullptr, flags))
        return;

    const std::string& path = format_slot ? iris->paths.mcd1_path : iris->paths.mcd0_path;

    PushFont(iris->ui.font_heading);
    Text("Slot %d", format_slot + 1);
    PopFont();

    Spacing();

    TextUnformatted(path.c_str());

    Spacing();
    TextDisabled(ICON_MS_WARNING " Every save on this card will be lost.");
    Spacing();
    Separator();
    Spacing();

    if (Button("Format")) {
        if (emu::format_memory_card(iris, format_slot)) {
            push_info(iris, "Memory card formatted successfully.");
        } else {
            push_info(iris, "Failed to format memory card.");
        }

        format_slot = -1;

        CloseCurrentPopup();
    } SameLine();

    if (Button("Cancel")) {
        format_slot = -1;

        CloseCurrentPopup();
    }

    EndPopup();
}

static const char* get_memory_card_type_name(int type) {
    switch (type) {
        case 0: return "None";
        case 1: return "PS2 Memory Card";
        case 2: return "PS1 Memory Card";
        case 3: return "PocketStation";
        default: return "Unknown";
    }

    return "Unknown";
}

void show_memory_card(Instance* iris, int slot) {
    using namespace ImGui;

    char label[9] = "##mcard0";

    label[7] = '0' + slot;

    if (BeginChild(label, ImVec2(0, 0))) {
        std::string& path = slot ? iris->paths.mcd1_path : iris->paths.mcd0_path;

        ImVec4 col = GetStyleColorVec4(iris->input.mcd_slot_type[slot] ? ImGuiCol_Text : ImGuiCol_TextDisabled);

        col.w = 1.0;

        InvisibleButton("##pad0", ImVec2(10, 10));

        Texture* tex = &iris->ui.ps2_memory_card_icon;

        if (iris->input.mcd_slot_type[slot] == 2) {
            tex = &iris->ui.ps1_memory_card_icon;
        } else if (iris->input.mcd_slot_type[slot] == 3) {
            tex = &iris->ui.pocketstation_icon;
        }

        SetCursorPosX((GetContentRegionAvail().x / 2.0) - (tex->width / 2.0));

        Image(
            (ImTextureID)(intptr_t)tex->descriptor_set,
            ImVec2(tex->width, tex->height),
            ImVec2(0, 0), ImVec2(1, 1),
            col,
            ImVec4(0.0, 0.0, 0.0, 0.0)
        );

        InvisibleButton("##pad1", ImVec2(10, 10));

        if (path.size() && !iris->input.mcd_slot_type[slot]) {
            TextColored(ImVec4(211.0/255.0, 167.0/255.0, 30.0/255.0, 1.0), ICON_MS_WARNING " Check file");

            if (IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
                if (BeginTooltip()) {
                    Text("Please check files ");
    
                    EndTooltip();
                }
            }
        }

        PushFont(iris->ui.font_heading);
        Text("%s", get_memory_card_type_name(iris->input.mcd_slot_type[slot]));
        PopFont();

        char it_label[7] = "##mcd0";
        char bt_label[10] = ICON_MS_FOLDER "##mcd0";
        char cr_label[15] = ICON_MS_NOTE_ADD "##mcdcr0";
        char br_label[15] = ICON_MS_FOLDER_OPEN "##mcdbr0";
        char fm_label[15] = ICON_MS_DELETE_SWEEP "##mcdfm0";
        char ed_label[10];

        snprintf(ed_label, 10, "%s##mcd0", iris->input.mcd_slot_type[slot] ? ICON_MS_ARROW_DOWNWARD : ICON_MS_ARROW_UPWARD);

        it_label[5] = '0' + slot;
        bt_label[8] = '0' + slot;
        cr_label[10] = '0' + slot;
        ed_label[8] = '0' + slot;
        br_label[10] = '0' + slot;
        fm_label[10] = '0' + slot;

        float spacing = GetStyle().ItemSpacing.x;
        float avail = GetContentRegionAvail().x;

        // Truncated so the row can never total more than the field above it and wrap.
        // The last button takes whatever that leaves over, landing the row on the same edge
        ImVec2 size((float)(int)((avail - spacing * 4.0f) / 5.0f), 0.0f);
        ImVec2 last(avail - (size.x + spacing) * 4.0f, 0.0f);

        SetNextItemWidth(avail);

        if (imgui::text_input(it_label, &path, "Not configured")) {
            if (iris->input.mcd_slot_type[slot])
                emu::attach_memory_card(iris, slot, path.c_str());
        }

        if (Button(bt_label, size)) {
            audio::mute(iris);

            auto f = pfd::open_file("Select Memory Card file for Slot 1", iris->paths.pref_path, {
                "Memory Card files (*.ps2; *.mcd; *.bin; *.psm; *.pocket)", "*.ps2 *.mcd *.bin *.psm *.pocket",
                "All Files (*.*)", "*"
            });

            while (!f.ready());

            audio::unmute(iris);

            if (f.result().size()) {
                path = f.result().at(0);

                emu::attach_memory_card(iris, slot, path.c_str());
            }
        }

        SetItemTooltip("Select an existing memory card image");

        SameLine();

        if (Button(cr_label, size))
            iris->applets.media_tool.open_for_slot(MEDIA_MEMORY_CARD, slot);

        SetItemTooltip("Create a new memory card image");

        SameLine();

        BeginDisabled((!iris->input.mcd_slot_type[slot]) && (!path.size()));

        if (Button(ed_label, size)) {
            if (iris->input.mcd_slot_type[slot]) {
                emu::detach_memory_card(iris, slot);
            } else {
                emu::attach_memory_card(iris, slot, path.c_str());
            }
        }

        EndDisabled();

        SetItemTooltip(iris->input.mcd_slot_type[slot] ? "Detach this memory card" : "Attach this memory card");

        SameLine();

        BeginDisabled((!iris->input.mcd_slot_type[slot]) && (!path.size()));

        if (Button(br_label, size))
            browse_device(iris, FE_DEV_MCD, slot);

        EndDisabled();

        SetItemTooltip("Browse the files on this memory card");

        SameLine();

        BeginDisabled(path.empty());

        if (Button(fm_label, last)) {
            format_slot = slot;
            format_pending = true;
        }

        EndDisabled();

        SetItemTooltip("Format this memory card, erasing every save on it");
    } EndChild();
}

void show_memory_card_settings(Instance* iris) {
    using namespace ImGui;

    static const char* const tabs[] = { "Slot 1", "Slot 2" };
    static int tab = 0;

    imgui::segmented("##mcardtabs", &tab, tabs, IM_ARRAYSIZE(tabs), segment_width(tabs, IM_ARRAYSIZE(tabs)));

    Spacing();

    show_memory_card(iris, tab);

    draw_format_prompt(iris);
}

static const char* const theme_names[] = {
    "Granite Neo",
    "ImGui Dark",
    "ImGui Light",
    "ImGui Classic",
    "Cherry",
    "Source",
    "Granite Neo Light",
    "Granite",
    "Nord",
    "Gruvbox",
    "Tokyo Night",
    "Catppuccin Mocha",
    "Catppuccin Latte",
    "Solarized Dark",
    "Sakura",
    "Sakura Light"
};

static_assert(IM_ARRAYSIZE(theme_names) == imgui::THEME_COUNT);

static const char* const codeview_color_scheme_names[] = {
    "Solarized Dark",
    "Solarized Light",
    "One Dark Pro",
    "Catppuccin Latte",
    "Catppuccin Frappé",
    "Catppuccin Macchiato",
    "Catppuccin Mocha"
};

#ifdef _WIN32
static const char* titlebar_style_names[] = {
    "Default",
    "Seamless"
};
#endif

static void show_library_settings(Instance* iris, Settings& draft) {
    using namespace ImGui;

    imgui::section(iris, "Game folders");

    int remove_index = -1;

    ImGuiTableFlags table_flags =
        ImGuiTableFlags_RowBg |
        ImGuiTableFlags_BordersOuter |
        ImGuiTableFlags_SizingFixedFit |
        ImGuiTableFlags_PadOuterX;

    if (BeginTable("##library-dirs", 2, table_flags)) {
        TableSetupColumn("Folder", ImGuiTableColumnFlags_WidthStretch);
        TableSetupColumn("##actions", ImGuiTableColumnFlags_WidthFixed);
        TableHeadersRow();

        if (iris->library.dirs.empty()) {
            TableNextRow();
            TableSetColumnIndex(0);
            AlignTextToFramePadding();
            TextDisabled("No folders added yet");
        }

        for (int i = 0; i < (int)iris->library.dirs.size(); i++) {
            PushID(i);

            TableNextRow();
            TableSetColumnIndex(0);
            AlignTextToFramePadding();
            Text(ICON_MS_FOLDER " %s", iris->library.dirs[i].c_str());

            if (IsItemHovered()) {
                SetTooltip("%s", iris->library.dirs[i].c_str());
            }

            TableSetColumnIndex(1);

            if (Button(ICON_MS_FOLDER_OPEN "##open")) {
                SDL_OpenURL(iris->library.dirs[i].c_str());
            }

            SameLine();

            if (Button(ICON_MS_DELETE "##remove")) {
                remove_index = i;
            }

            PopID();
        }

        EndTable();
    }

    if (remove_index >= 0) {
        iris->library.dirs.erase(iris->library.dirs.begin() + remove_index);
    }

    Spacing();

    if (Button(ICON_MS_CREATE_NEW_FOLDER " Add folder...")) {
        audio::mute(iris);

        auto f = pfd::select_folder("Select a folder with games", "", pfd::opt::none);

        while (!f.ready());

        audio::unmute(iris);

        std::string result = f.result();

        if (result.size() && std::find(iris->library.dirs.begin(), iris->library.dirs.end(), result) == iris->library.dirs.end()) {
            iris->library.dirs.push_back(result);
        }
    }

    SameLine();

    if (Button(ICON_MS_REFRESH " Rescan")) {
        library::rescan(iris);
    }

    Spacing();

    imgui::section(iris, "Options");

    PushStyleVarY(ImGuiStyleVar_FramePadding, 2.0F);
    Checkbox("Scan subfolders", &draft.library.recursive);
    Checkbox("Show library on startup", &draft.library.show_on_startup);
    Checkbox("Download covers and game titles", &draft.library.download_covers);
    Checkbox("Hide paired track/data files (BIN/MDF)", &draft.library.hide_track_files);
    PopStyleVar();

    Spacing();

    imgui::section(iris, "Covers");

    if (Button(ICON_MS_REFRESH " Retry missing covers")) {
        library::refresh_covers(iris);
    }

    SameLine();

    if (Button(ICON_MS_DELETE " Clear cover cache")) {
        library::clear_cover_cache(iris);
    }

    SameLine();

    if (Button(ICON_MS_FOLDER_OPEN " Open covers folder")) {
        std::string path = (std::filesystem::path(iris->paths.pref_path) / "library" / "covers").string();

        SDL_OpenURL(path.c_str());
    }

    TextDisabled("Put <serial>.png or <serial>.jpg in the covers folder to use your own cover art.");
    TextDisabled("Add custom arcade covers in covers/arcade/<set>.png");
}

static void show_misc_settings(Instance* iris, Settings& draft) {
    using namespace ImGui;

    imgui::section(iris, "Style");

    Text("Theme");

#define THEME(id)     if (imgui::Selectable(theme_names[id], draft.ui.theme == id)) {         draft.ui.theme = id;     }

SetNextItemWidth(300);
    if (BeginCombo("##theme", theme_names[draft.ui.theme])) {
        PushFont(iris->ui.font_small);
        TextDisabled("Dark");
        PopFont();

        THEME(imgui::GRANITE_NEO);
        THEME(imgui::GRANITE);
        THEME(imgui::NORD);
        THEME(imgui::GRUVBOX);
        THEME(imgui::TOKYO_NIGHT);
        THEME(imgui::MOCHA);
        THEME(imgui::SOLARIZED);
        THEME(imgui::SAKURA);
        THEME(imgui::IMGUI_DARK);
        THEME(imgui::IMGUI_CLASSIC);
        THEME(imgui::CHERRY);
        THEME(imgui::SOURCE);

        PushFont(iris->ui.font_small);
        TextDisabled("Light");
        PopFont();

        THEME(imgui::GRANITE_NEO_LIGHT);
        THEME(imgui::LATTE);
        THEME(imgui::SAKURA_LIGHT);
        THEME(imgui::IMGUI_LIGHT);

        EndCombo();
    }

#undef THEME

    Text("Background color");

    ColorEdit3("##bgcolor", draft.ui.background_color.data());

    Text("UI scale");

    DragFloat("##uiscale", &draft.ui.scale, 0.05f, 0.5f, 1.5f, "%.1f");

    PushStyleVarY(ImGuiStyleVar_FramePadding, 2.0F);
    Checkbox("Enable viewports", &draft.ui.enable_viewports); SameLine();
    PopStyleVar();

    // restart_note(draft.ui.enable_viewports != iris->applets.settings.startup.ui.enable_viewports);

#ifdef _WIN32
    Text("Titlebar style (Windows only)");

    SetNextItemWidth(300);

    if (BeginCombo("##titlebar_style", titlebar_style_names[draft.ui.windows_titlebar_style])) {
        for (int i = 0; i < 2; i++) {
            if (imgui::Selectable(titlebar_style_names[i], draft.ui.windows_titlebar_style == i)) {
                draft.ui.windows_titlebar_style = i;
            }
        }

        EndCombo();
    }
#endif

#ifdef IRIS_HAS_DARK_TITLEBAR
    PushStyleVarY(ImGuiStyleVar_FramePadding, 2.0F);

#ifdef _WIN32
    BeginDisabled(draft.ui.windows_titlebar_style != IRIS_TITLEBAR_DEFAULT);
#endif

    Checkbox(" Dark titlebar", &draft.ui.dark_titlebar);

#ifdef _WIN32
    EndDisabled();

    Checkbox(" Show window borders", &draft.ui.windows_enable_borders);
#endif

    PopStyleVar();
#endif

    imgui::section(iris, "Prompts");

    PushStyleVarY(ImGuiStyleVar_FramePadding, 2.0F);
    Checkbox("Confirm before exiting a game with Esc", &draft.ui.confirm_exit);
    Checkbox("Warn when opening unrecognized files", &draft.ui.warn_unknown_files);
    PopStyleVar();

    if (updater::supported()) {
        imgui::section(iris, "Updates");

        PushStyleVarY(ImGuiStyleVar_FramePadding, 2.0F);
        Checkbox("Check for updates on startup", &draft.updates.check_on_startup);
        PopStyleVar();

        const bool checking = updater::is_checking(iris->updates.checker);

        BeginDisabled(checking);

        if (Button(checking ? "Checking...###checknow" : "Check now###checknow")) {
            request_update_check(iris, true);
        }

        EndDisabled();

        if (iris->updates.has_backup) {
            const std::string& previous = iris->updates.previous_version;

            std::string label = previous.empty() ?
                std::string("Restore previous version###restore") :
                "Restore Iris " + previous + "###restore";

            SameLine();

            if (Button(label.c_str())) {
                restore_prompt_pending = true;
            }
        }
    }

    imgui::section(iris, "Codeview");

#define SCHEME(str, id) \
    if (Selectable(str, draft.ui.codeview_color_scheme == id)) { \
        draft.ui.codeview_color_scheme = id; \
    }

    Text("Color scheme");

    SetNextItemWidth(300);

    if (BeginCombo("##codeview_color_scheme", codeview_color_scheme_names[draft.ui.codeview_color_scheme])) {
        PushFont(iris->ui.font_small);
        TextDisabled("Dark");
        PopFont();

        SCHEME("Solarized Dark", imgui::CodeviewColorScheme::SOLARIZED_DARK);
        SCHEME("One Dark Pro", imgui::CodeviewColorScheme::ONE_DARK_PRO);
        SCHEME("Catppuccin Mocha", imgui::CodeviewColorScheme::CATPPUCCIN_MOCHA);
        SCHEME("Catppuccin Macchiato", imgui::CodeviewColorScheme::CATPPUCCIN_MACCHIATO);
        SCHEME("Catppuccin Frappé", imgui::CodeviewColorScheme::CATPPUCCIN_FRAPPE);

        PushFont(iris->ui.font_small);
        TextDisabled("Light");
        PopFont();

        SCHEME("Solarized Light", imgui::CodeviewColorScheme::SOLARIZED_LIGHT);
        SCHEME("Catppuccin Latte", imgui::CodeviewColorScheme::CATPPUCCIN_LATTE);

        EndCombo();
    }

#undef SCHEME

    bool use_scheme_background = !draft.ui.codeview_use_theme_background;

    PushStyleVarY(ImGuiStyleVar_FramePadding, 2.0F);

    if (Checkbox("Use scheme background", &use_scheme_background))  {
        draft.ui.codeview_use_theme_background = !use_scheme_background;
    }

    PopStyleVar();

    Text("Font scale");

    DragFloat("##codeview_font_scale", &draft.ui.codeview_font_scale, 0.05f, 0.75f, 1.5f, "%.1f");

    imgui::section(iris, "Screenshots");

    const char* format_names[] = {
        "PNG",
        "BMP",
        "JPG",
        "TGA"
    };

    const char* jpg_quality_names[] = {
        "Minimum", // 1
        "Low", // 25
        "Medium", // 50
        "High", // 90
        "Maximum", // 100
        "Custom..."
    };

    const char* mode_names[] = {
        "Internal",
        "Display"
    };

    Text("Format");

    SetNextItemWidth(300);

    if (BeginCombo("##screenshotformat", format_names[draft.screenshots.format])) {
        for (int i = 0; i < 4; i++) {
            if (imgui::Selectable(format_names[i], draft.screenshots.format == i)) {
                draft.screenshots.format = i;
            }
        }

        EndCombo();
    }

    Text("Resolution mode");

    SetNextItemWidth(300);

    if (BeginCombo("##screenshotmode", mode_names[draft.screenshots.mode])) {
        for (int i = 0; i < 2; i++) {
            if (imgui::Selectable(mode_names[i], draft.screenshots.mode == i)) {
                draft.screenshots.mode = i;
            }
        }

        EndCombo();
    }

    if (draft.screenshots.format == render::JPG) {
        Text("JPG Quality");

        SetNextItemWidth(300);

        if (BeginCombo("##jpgquality", jpg_quality_names[draft.screenshots.jpg_quality_mode])) {
            for (int i = 0; i < 6; i++) {
                if (imgui::Selectable(jpg_quality_names[i], draft.screenshots.jpg_quality_mode == i)) {
                    draft.screenshots.jpg_quality_mode = i;
                }
            }

            EndCombo();
        }

        if (draft.screenshots.jpg_quality_mode == render::CUSTOM) {
            SliderInt("Quality##jpgqualitycustom", &draft.screenshots.jpg_quality, 1, 100, "%d", ImGuiSliderFlags_AlwaysClamp);
        }
    }

    PushStyleVarY(ImGuiStyleVar_FramePadding, 2.0F);
    Checkbox(" Include shader processing", &draft.screenshots.shader_processing);
    PopStyleVar();

    imgui::section(iris, "MagicGate");

    PushStyleVarY(ImGuiStyleVar_FramePadding, 2.0F);

    Checkbox(" Enable MagicGate", &draft.magicgate.enabled);

    SameLine();

    SeparatorEx(ImGuiSeparatorFlags_Vertical);

    SameLine();

    AlignTextToFramePadding();

    if (iris->settings.magicgate.enabled && cdvd::mg_ready(iris->ps2->cdvd)) {
        imgui::badge(ICON_MS_CHECK "  Ready", imgui::BADGE_GREEN);
    } else {
        imgui::badge(ICON_MS_INFO "  Fallback (HLE)", imgui::BADGE_AMBER);
    }

    PopStyleVar();

    Spacing();

    BeginDisabled(!draft.magicgate.enabled);

    mg_key_input(iris, "Encrypted key store", "##mecha_eks", draft.magicgate.eks_path);
    mg_key_input(iris, "Key store key", "##mecha_kek", draft.magicgate.kek_path);
    mg_key_input(iris, "Card key store", "##mecha_cks", draft.magicgate.cks_path);
    mg_key_input(iris, "Challenge IV", "##mecha_civ", draft.magicgate.civ_path);
    mg_key_input(iris, "Arcade KELF kbit", "##mecha_kbit", draft.magicgate.kelf_kbit_path);
    mg_key_input(iris, "Arcade KELF kc", "##mecha_kc", draft.magicgate.kelf_kc_path);

    EndDisabled();
}

static const char* builtin_shader_names[] = {
    "iris-ntsc-encoder",
    "iris-ntsc-decoder",
    "iris-ntsc-curvature",
    "iris-ntsc-scanlines",
    "iris-ntsc-noise",
};

static const char* presets[] = {
    "NTSC codec",
    0
};

static void show_shader_settings(Instance* iris, Settings& draft) {
    using namespace ImGui;

    static const char* selected_shader = "";

    PushStyleVarY(ImGuiStyleVar_FramePadding, 2.0f);
    Checkbox(" Enable shaders", &draft.shaders.enabled);
    PopStyleVar();

    Separator();

    Text("Add shader");

    SetNextItemWidth(300);

    if (BeginCombo("##combo", selected_shader)) {
        for (int i = 0; i < IM_ARRAYSIZE(builtin_shader_names); i++) {
            if (imgui::Selectable(builtin_shader_names[i], selected_shader == builtin_shader_names[i])) {
                selected_shader = builtin_shader_names[i];
            }
        }

        EndCombo();
    } SameLine();

    if (Button(ICON_MS_ADD)) {
        if (selected_shader && selected_shader[0]) {
            std::string shader(selected_shader);

            shaders::push(iris, selected_shader);
        }
    } SameLine();

    if (Button(ICON_MS_REMOVE_SELECTION)) {
        shaders::clear(iris);
    }

    // Text("Preset");

    SetNextItemWidth(300);

    // if (BeginCombo("##presets", selected_shader)) {
    //     for (int i = 0; i < 3; i++) {
    //         if (imgui::Selectable(presets[i], selected_shader == builtin_shader_names[i])) {
    //             selected_shader = builtin_shader_names[i];
    //         }
    //     }

    //     EndCombo();
    // }

    if (BeginTable("##shaders", 1, ImGuiTableFlags_SizingFixedSame | ImGuiTableFlags_RowBg)) {
        for (int i = 0; i < shaders::count(iris); i++) {
            TableNextRow();

            char bypass[16];
            char del[16];
            char id[1024];

            snprintf(bypass, 16, "%s##%d", shaders::at(iris, i)->bypass ? ICON_MS_CHECK_BOX_OUTLINE_BLANK : ICON_MS_CHECK_BOX, i);
            snprintf(del, 16, ICON_MS_DELETE "##%d", i);
            snprintf(id, 1024, "%s##%d", shaders::at(iris, i)->get_id().c_str(), i);

            TableSetColumnIndex(0);
            if (SmallButton(del)) {
                iris->vk.shader_passes.erase(iris->vk.shader_passes.begin() + i);

                break;
            } SameLine();

            if (SmallButton(bypass)) {
                shaders::at(iris, i)->bypass = !shaders::at(iris, i)->bypass;
            } SameLine();

            Selectable(id, false, ImGuiSelectableFlags_SpanAllColumns);

            if (BeginDragDropSource()) {
                SetDragDropPayload("SHADER_DND_PAYLOAD", &i, sizeof(int));

                EndDragDropSource();
            }

            if (BeginDragDropTarget()) {
                if (const ImGuiPayload* payload = AcceptDragDropPayload("SHADER_DND_PAYLOAD")) {
                    int src = *(int*)payload->Data;

                    shaders::swap(iris, src, i);
                }

                EndDragDropTarget();
            }
        }

        EndTable();
    }
}

static void show_device_settings(Instance* iris, Settings& draft) {
    using namespace ImGui;

    imgui::section(iris, "host");

    PushStyleVarY(ImGuiStyleVar_FramePadding, 2.0F);

    Checkbox("Use ELF directory as host", &draft.devices.host_from_elf);

    PopStyleVar();

    if (IsItemHovered()) {
        SetTooltip("Point host: at the folder of the loaded ELF, so relative file accesses resolve next to it");
    }

    BeginDisabled(draft.devices.host_from_elf);

    const char* host_hint = "Working directory";

    if (draft.devices.host_from_elf) {
        if (iris->paths.host_elf_dir.size()) {
            host_hint = iris->paths.host_elf_dir.c_str();
        } else {
            host_hint = "ELF folder";
        }
    }

    SetNextItemWidth(300);

    InputTextWithHint("##host-path", host_hint, &draft.devices.host_path);

    SameLine();

    if (Button(ICON_MS_FOLDER "##host-pick")) {
        audio::mute(iris);

        auto f = pfd::select_folder("Select host folder", "", pfd::opt::none);

        while (!f.ready());

        audio::unmute(iris);

        std::string result = f.result();

        if (result.size()) {
            draft.devices.host_path = result;
        }
    }

    EndDisabled();

    Spacing();

    imgui::section(iris, "Additional devices");

    int remove_index = -1;

    if (BeginTable("##device-maps", 3, ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_BordersInnerH)) {
        TableSetupColumn("Device", ImGuiTableColumnFlags_WidthFixed, 110.0f);
        TableSetupColumn("Host folder", ImGuiTableColumnFlags_WidthStretch);
        TableSetupColumn("##actions", ImGuiTableColumnFlags_WidthFixed);
        TableHeadersRow();

        for (int i = 0; i < (int)draft.devices.maps.size(); i++) {
            PushID(i);

            TableNextRow();

            TableSetColumnIndex(0);
            SetNextItemWidth(-1);
            InputTextWithHint("##device", "mass0", &draft.devices.maps[i].first);

            TableSetColumnIndex(1);
            SetNextItemWidth(-1);

            const char* path_hint;

#ifdef _WIN32
            path_hint = "C:/foo/usb";
#else
            path_hint = "/home/user/foo/usb";
#endif
            InputTextWithHint("##host", path_hint, &draft.devices.maps[i].second);

            TableSetColumnIndex(2);

            if (Button(ICON_MS_FOLDER "##pick")) {
                audio::mute(iris);

                auto f = pfd::select_folder("Select host folder", "", pfd::opt::none);

                while (!f.ready());

                audio::unmute(iris);

                std::string result = f.result();

                if (result.size()) {
                    draft.devices.maps[i].second = result;
                }
            }

            SameLine();

            if (Button(ICON_MS_DELETE "##del"))
                remove_index = i;

            PopID();
        }

        EndTable();
    }

    if (remove_index >= 0) {
        draft.devices.maps.erase(draft.devices.maps.begin() + remove_index);
    }

    Spacing();

    if (Button(ICON_MS_ADD " Add mapping")) {
        draft.devices.maps.emplace_back("", "");
    }
}

bool SettingsWindow::begin() {
    using namespace ImGui;

    hovered = false;

    SetNextWindowSize(ImVec2(675, 500), ImGuiCond_FirstUseEver);
    PushStyleVar(ImGuiStyleVar_WindowMinSize, ImVec2(675, 500));

    if (GetIO().ConfigFlags & ImGuiConfigFlags_ViewportsEnable && !GetIO().ConfigViewportsNoDecoration)
        flags |= ImGuiWindowFlags_NoTitleBar;

    bool visible = Begin(title, &open, flags);

    if (!open && dirty()) {
        open = true;
        close_prompt_pending = true;
    }

    return visible;
}

void SettingsWindow::end() {
    ImGui::End();
    ImGui::PopStyleVar();
}

void SettingsWindow::on_render() {
    using namespace ImGui;

    sync_draft();

    const ImGuiStyle& style = GetStyle();
    const float footer_height = GetFrameHeight() + style.WindowPadding.y * 2.0F;
    const float footer_top = GetWindowPos().y + GetWindowSize().y - footer_height;

    const float body_height = (std::max)(footer_top - GetCursorScreenPos().y - style.WindowPadding.y, 0.0F);

    PushStyleVarX(ImGuiStyleVar_ButtonTextAlign, 0.0);
    PushStyleVarY(ImGuiStyleVar_ItemSpacing, 6.0);

    if (BeginChild("##sidebar", ImVec2(175, body_height), ImGuiChildFlags_Borders)) {
        for (int i = 0; settings_buttons[i]; i++) {
            if (selected == i) PushStyleColor(ImGuiCol_Button, GetStyle().Colors[ImGuiCol_ButtonHovered]);

            bool pressed = Button(settings_buttons[i], ImVec2(175, 35));

            if (selected == i) PopStyleColor();

            if (page_dirty(i)) {
                ImVec2 min = GetItemRectMin();
                ImVec2 max = GetItemRectMax();
                float right = (std::min)(max.x, GetWindowPos().x + GetWindowSize().x - GetStyle().WindowPadding.x);
                ImVec2 center(right - 10.0F, (min.y + max.y) * 0.5F);

                GetWindowDrawList()->AddCircleFilled(center, 3.5F, GetColorU32(SETTINGS_AMBER));
            }

            if (pressed) {
                selected = i;
            }
        }
    } EndChild(); SameLine(0.0, 10.0);

    PopStyleVar(2);

    if (BeginChild("##content", ImVec2(0, body_height))) {
        render_override_notice();

        switch (selected) {
            case 0: show_system_settings(iris, draft); break;
            case 1: show_paths_settings(iris, draft); break;
            case 2: show_library_settings(iris, draft); break;
            case 3: show_graphics_settings(iris, draft); break;
            case 4: show_shader_settings(iris, draft); break;
            case 5: show_input_settings(iris, draft); break;
            case 6: show_memory_card_settings(iris); break;
            case 7: show_usb_settings(iris); break;
            case 8: show_device_settings(iris, draft); break;
            case 9: show_misc_settings(iris, draft); break;
        }
    } EndChild();

    preview();

    render_footer(footer_top);

    draw_reset_prompt(iris);
    draw_restore_prompt(iris);
    draw_close_prompt();
}

}
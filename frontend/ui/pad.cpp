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
#include <cfenv>
#include <cmath>
#include <iterator>

#include "iris.hpp"

#include "res/IconsMaterialSymbols.h"
#include "ps2.hpp"
#include "widgets.hpp"

#include "imgui_internal.h"

namespace iris {

using namespace widgets;

using dev::ds::Ds;

static constexpr float PAD_DISPLAY_WIDTH = 340.0f;
static constexpr float PAD_WIDTH = 800.0f;
static constexpr float PAD_HEIGHT = 500.0f;
static constexpr float PAD_MARGIN = 36.0f;
static constexpr float STICK_RADIUS = 60.0f;

struct PollRate {
    const Ds* ds = nullptr;
    uint64_t polls = 0;
    int64_t cycles = 0;
    double rate = 0.0;
};

static PollRate poll_rates[2];

struct PadMode {
    const char* name;
    uint8_t id;
    ImVec4 color;
};

static const PadMode pad_modes[] = {
    { "Digital", 0x41, imgui::BADGE_AMBER },
    { "Analog", 0x73, imgui::BADGE_SKY },
    { "DualShock 2", 0x79, imgui::BADGE_GREEN }
};

struct PadCanvas {
    ImDrawList* draw_list;
    ImVec2 origin;
    float scale;

    ImVec2 at(float x, float y) const {
        return ImVec2(origin.x + x * scale, origin.y + y * scale);
    }
};

static const PadMode& get_mode(const Ds* ds) {
    return pad_modes[std::clamp(ds->mode, 0, 2)];
}

static const char* get_command_name(int cmd) {
    switch (cmd) {
        case 0x40: return "Set VREF";
        case 0x41: return "Query response mask";
        case 0x42: return "Read data";
        case 0x43: return "Config mode";
        case 0x44: return "Set mode";
        case 0x45: return "Query model";
        case 0x46: return "Query actuator";
        case 0x47: return "Query combination";
        case 0x4c: return "Query mode";
        case 0x4d: return "Map motors";
        case 0x4f: return "Set response mask";
    }

    return "Unknown";
}

static uint8_t get_axis(const Ds* ds, int axis) {
    if (ds->axis_override[axis] >= 0)
        return (uint8_t)ds->axis_override[axis];

    switch (axis) {
        case dev::ds::RIGHT_V: return ds->ax_right_y;
        case dev::ds::RIGHT_H: return ds->ax_right_x;
        case dev::ds::LEFT_V: return ds->ax_left_y;
    }

    return ds->ax_left_x;
}

static float normalize_axis(uint8_t value) {
    return value > 0x7f ? (value - 0x7f) / 128.0f : (value - 0x7f) / 127.0f;
}

static bool is_scripted(const Ds* ds) {
    return ds->held || std::any_of(std::begin(ds->axis_override), std::end(ds->axis_override), [](int v) { return v >= 0; });
}

static std::string get_device_name(Instance* iris, int slot) {
    InputDevice* device = iris->input.input_devices[slot];

    if (!device)
        return "";

    if (device->get_type() == 0)
        return "Keyboard";

    const char* name = SDL_GetGamepadNameForID(static_cast<GamepadDevice*>(device)->get_id());

    return name ? name : "Unknown gamepad";
}

static double get_poll_rate(Instance* iris, const Ds* ds, int slot) {
    PollRate* p = &poll_rates[slot];

    int64_t now = iris->ps2->sched->now;
    int64_t second = (int64_t)iris->ps2->gs->ee_clock * std::max(1, (int)iris->ps2->timescale);
    int64_t elapsed = now - p->cycles;

    const bool stale = p->ds != ds || elapsed < 0 || elapsed > second || ds->polls < p->polls;

    if (stale) {
        *p = { ds, ds->polls, now, 0.0 };
    } else if (elapsed >= second / 2) {
        *p = { ds, ds->polls, now, (double)(ds->polls - p->polls) * second / elapsed };
    }

    return p->rate;
}

static ImU32 get_button_color(const Ds* ds, uint32_t button, float alpha = 1.0f) {
    ImVec4 color = (ds->held & button) ? imgui::BADGE_AMBER : imgui::BADGE_SKY;

    color.w = alpha;

    if ((ds->held & button) || !(ds->buttons & button))
        return ImGui::GetColorU32(color);

    return 0;
}

static void draw_polygon(const PadCanvas& c, const ImVec2* points, int count, ImU32 color) {
    for (int i = 0; i < count; i++) {
        c.draw_list->PathLineTo(c.at(points[i].x, points[i].y));
    }

    c.draw_list->PathFillConcave(color);
}

static void draw_dpad_button(const PadCanvas& c, const Ds* ds, uint32_t button, float dx, float dy) {
    static const ImVec2 shape[] = { { -18, -63 }, { 18, -63 }, { 18, -31 }, { 0, -19 }, { -18, -31 } };

    ImU32 color = get_button_color(ds, button);

    if (!color)
        return;

    ImVec2 points[std::size(shape)];

    for (size_t i = 0; i < std::size(shape); i++) {
        points[i] = ImVec2(167.0f - shape[i].x * dy - shape[i].y * dx, 187.0f + shape[i].x * dx - shape[i].y * dy);
    }

    draw_polygon(c, points, (int)std::size(points), color);
}

static void draw_circle_button(const PadCanvas& c, const Ds* ds, uint32_t button, float x, float y) {
    if (ImU32 color = get_button_color(ds, button)) {
        c.draw_list->AddCircleFilled(c.at(x, y), 27.0f * c.scale, color);
    }
}

static void draw_shoulder_label(const PadCanvas& c, const char* text, float x, float y, ImU32 color) {
    ImVec2 size = ImGui::CalcTextSize(text);
    ImVec2 pos = c.at(x, y);

    c.draw_list->AddText(ImVec2(IM_ROUND(pos.x - size.x * 0.5f), IM_ROUND(pos.y - size.y * 0.5f)), color, text);
}

static void draw_shoulder(const PadCanvas& c, const Ds* ds, uint32_t trigger, uint32_t bumper, const char* trigger_name, const char* bumper_name, float x) {
    static const ImVec2 bumper_shape[] = {
        { -57, 28 }, { -30, 19 }, { 0, 16 }, { 30, 19 }, { 57, 28 }, { 66, 82 },
        { 50, 74 }, { 25, 66 }, { 0, 64 }, { -25, 66 }, { -50, 74 }, { -66, 82 }
    };

    static const ImVec2 trigger_shape[] = {
        { -50, 22 }, { -40, 12 }, { -20, 7 }, { 0, 6 }, { 20, 7 }, { 40, 12 }, { 50, 22 },
        { 30, 18 }, { 0, 15 }, { -30, 18 }
    };

    ImVec2 points[std::size(bumper_shape)];

    ImU32 idle = ImGui::GetColorU32(ImGuiCol_TextDisabled);
    ImU32 bumper_color = get_button_color(ds, bumper);
    ImU32 trigger_color = get_button_color(ds, trigger);

    if (bumper_color) {
        for (size_t i = 0; i < std::size(bumper_shape); i++) {
            points[i] = ImVec2(x + bumper_shape[i].x, bumper_shape[i].y);
        }

        draw_polygon(c, points, (int)std::size(bumper_shape), bumper_color);
    }

    if (trigger_color) {
        for (size_t i = 0; i < std::size(trigger_shape); i++) {
            points[i] = ImVec2(x + trigger_shape[i].x, trigger_shape[i].y);
        }

        draw_polygon(c, points, (int)std::size(trigger_shape), trigger_color);
    }

    draw_shoulder_label(c, trigger_name, x, -14.0f, trigger_color ? trigger_color : idle);
    draw_shoulder_label(c, bumper_name, x, 42.0f, bumper_color ? ImGui::GetColorU32(ImGuiCol_Text) : idle);
}

static void draw_stick(const PadCanvas& c, const Ds* ds, uint32_t button, int axis_h, int axis_v, float x) {
    static constexpr float Y = 308.0f;

    const bool overridden = ds->axis_override[axis_h] >= 0 || ds->axis_override[axis_v] >= 0;

    if (ImU32 color = get_button_color(ds, button, 0.45f)) {
        c.draw_list->AddCircleFilled(c.at(x, Y), STICK_RADIUS * c.scale, color);
    }

    if (!ds->mode)
        return;

    ImVec2 offset(normalize_axis(get_axis(ds, axis_h)), normalize_axis(get_axis(ds, axis_v)));

    float length = std::sqrt(offset.x * offset.x + offset.y * offset.y);

    if (length > 1.0f) {
        offset.x /= length;
        offset.y /= length;
    }

    float range = STICK_RADIUS - 14.0f;

    ImVec2 center = c.at(x, Y);
    ImVec2 dot = c.at(x + offset.x * range, Y + offset.y * range);
    ImU32 color = ImGui::GetColorU32(overridden ? imgui::BADGE_AMBER : imgui::BADGE_GREEN);

    c.draw_list->AddLine(center, dot, color, 2.0f);
    c.draw_list->AddCircleFilled(dot, 11.0f * c.scale, color);
}

static void show_pad(Instance* iris, const Ds* ds, float width) {
    using namespace ImGui;

    const Texture* tex = &iris->ui.dualshock2_icon;

    PadCanvas c;

    c.draw_list = GetWindowDrawList();
    c.scale = width / PAD_WIDTH;
    c.origin = GetCursorScreenPos();
    c.origin.y += PAD_MARGIN * c.scale;

    Dummy(ImVec2(width, (PAD_HEIGHT + PAD_MARGIN) * c.scale));

    PushFont(iris->ui.font_small_code);

    draw_shoulder(c, ds, dev::ds::L2, dev::ds::L1, "L2", "L1", 167.0f);
    draw_shoulder(c, ds, dev::ds::R2, dev::ds::R1, "R2", "R1", 637.0f);

    PopFont();

    draw_dpad_button(c, ds, dev::ds::UP, 0.0f, -1.0f);
    draw_dpad_button(c, ds, dev::ds::DOWN, 0.0f, 1.0f);
    draw_dpad_button(c, ds, dev::ds::LEFT, -1.0f, 0.0f);
    draw_dpad_button(c, ds, dev::ds::RIGHT, 1.0f, 0.0f);

    draw_circle_button(c, ds, dev::ds::TRIANGLE, 637.0f, 129.0f);
    draw_circle_button(c, ds, dev::ds::SQUARE, 579.0f, 187.0f);
    draw_circle_button(c, ds, dev::ds::CIRCLE, 695.0f, 187.0f);
    draw_circle_button(c, ds, dev::ds::CROSS, 637.0f, 245.0f);

    if (ImU32 color = get_button_color(ds, dev::ds::SELECT))
        c.draw_list->AddRectFilled(c.at(315.0f, 171.0f), c.at(358.0f, 193.0f), color);

    if (ImU32 color = get_button_color(ds, dev::ds::START))
        c.draw_list->AddTriangleFilled(c.at(451.0f, 171.0f), c.at(490.0f, 182.0f), c.at(451.0f, 193.0f), color);

    if (ds->mode) {
        c.draw_list->AddRectFilled(c.at(381.0f, 249.0f), c.at(424.0f, 271.0f), GetColorU32(imgui::BADGE_RED));
    }

    draw_stick(c, ds, dev::ds::L3, dev::ds::LEFT_H, dev::ds::LEFT_V, 287.0f);
    draw_stick(c, ds, dev::ds::R3, dev::ds::RIGHT_H, dev::ds::RIGHT_V, 516.0f);

    ImVec2 inset(0.5f / tex->width, 0.5f / tex->height);

    c.draw_list->AddImage(
        (ImTextureID)(intptr_t)tex->descriptor_set,
        c.at(0.0f, 0.0f), c.at(PAD_WIDTH, PAD_HEIGHT),
        inset, ImVec2(1.0f - inset.x, 1.0f - inset.y),
        GetColorU32(ImGuiCol_Text)
    );
}

static void show_controller_fields(Instance* iris, const Ds* ds, int slot) {
    using namespace ImGui;

    const PadMode& mode = get_mode(ds);

    imgui::section(iris, "Controller");

    if (begin_fields("##controller")) {
        field_label("Mode");
        TextColored(mode.color, "%s", mode.name);
        field_note("ID %02x", mode.id);

        field_label("Analog button");
        Text("%s", ds->lock ? "Locked by the game" : "Unlocked");

        field_label("Config mode");
        token(ds->config_mode ? "Active" : "Inactive", ds->config_mode != 0, imgui::BADGE_AMBER);

        field(iris, "Response mask", "%02x %02x", ds->mask[0] & 0xff, ds->mask[1] & 0xff);

        field_label("Last command");

        if (ds->last_cmd) {
            Text("%s", get_command_name(ds->last_cmd));

            field_note("%02x", ds->last_cmd);
        } else {
            TextDisabled("None");
        }

        field(iris, "Polls", "%llu", (unsigned long long)ds->polls);
        field_note("%.1f/s", get_poll_rate(iris, ds, slot));

        EndTable();
    }
}

static void show_input_fields(Instance* iris, const Ds* ds, int slot) {
    using namespace ImGui;

    imgui::section(iris, "Input");

    if (begin_fields("##input")) {
        std::string device = get_device_name(iris, slot);

        const int map = iris->input.input_map[slot];
        const bool mapped = map >= 0 && map < (int)iris->settings.input.maps.size();

        field_label("Device");
        token(device.empty() ? "None" : device.c_str(), !device.empty(), GetStyleColorVec4(ImGuiCol_Text));

        field_label("Mapping");
        token(mapped ? iris->settings.input.maps[map].name.c_str() : "None", mapped, GetStyleColorVec4(ImGuiCol_Text));

        field_label("Script");
        token(is_scripted(ds) ? "Holding inputs" : "Inactive", is_scripted(ds), imgui::BADGE_AMBER);

        field(iris, "Buttons", "%04x", ds->buttons & ~ds->held & 0xffff);
        field_note("active low");

        EndTable();
    }
}

static void show_stick_fields(Instance* iris, const Ds* ds) {
    using namespace ImGui;

    static const struct {
        const char* name;
        int axis;
    } axes[] = {
        { "Left X", dev::ds::LEFT_H },
        { "Left Y", dev::ds::LEFT_V },
        { "Right X", dev::ds::RIGHT_H },
        { "Right Y", dev::ds::RIGHT_V }
    };

    imgui::section(iris, "Sticks");

    BeginDisabled(!ds->mode);

    if (begin_fields("##sticks")) {
        for (const auto& a : axes) {
            uint8_t value = get_axis(ds, a.axis);

            field(iris, a.name, "%02x", value);
            field_note("%+.2f", normalize_axis(value));

            if (ds->axis_override[a.axis] >= 0) {
                SameLine();
                tokens_begin(iris);
                token("SCRIPT", true, imgui::BADGE_AMBER);
                tokens_end();
            }
        }

        EndTable();
    }

    EndDisabled();

    if (!ds->mode) {
        TextDisabled("Not sent in digital mode");
    }
}

static void show_pressure_fields(Instance* iris, const Ds* ds) {
    using namespace ImGui;

    static const struct {
        const char* name;
        uint32_t button;
    } buttons[] = {
        { "Up", dev::ds::UP }, { "Triangle", dev::ds::TRIANGLE },
        { "Down", dev::ds::DOWN }, { "Cross", dev::ds::CROSS },
        { "Left", dev::ds::LEFT }, { "Square", dev::ds::SQUARE },
        { "Right", dev::ds::RIGHT }, { "Circle", dev::ds::CIRCLE },
        { "L1", dev::ds::L1 }, { "R1", dev::ds::R1 },
        { "L2", dev::ds::L2 }, { "R2", dev::ds::R2 }
    };

    imgui::section(iris, "Pressure");

    bool sent = ds->mode == 2;

    BeginDisabled(!sent);

    if (BeginTable("##pressure", 4, ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_NoSavedSettings)) {
        TableSetupColumn("##lname", ImGuiTableColumnFlags_WidthFixed);
        TableSetupColumn("##lbar", ImGuiTableColumnFlags_WidthStretch);
        TableSetupColumn("##rname", ImGuiTableColumnFlags_WidthFixed);
        TableSetupColumn("##rbar", ImGuiTableColumnFlags_WidthStretch);

        for (const auto& b : buttons) {
            const bool pressed = !(ds->buttons & ~ds->held & b.button);
            const bool held = ds->held & b.button;

            TableNextColumn();
            TextDisabled("%s", b.name);

            TableNextColumn();
            PushFont(iris->ui.font_small_code);

            // fake the pressure gauge until we implement
            // pressure values
            level_bar(pressed ? 1.0f : 0.0f, std::max(1.0f, GetContentRegionAvail().x), pressed ? "ff" : "00", held ? imgui::BADGE_AMBER : imgui::BADGE_SKY);
            PopFont();
        }

        EndTable();
    }

    EndDisabled();

    if (!sent) {
        TextDisabled("Only sent in DualShock 2 mode");
    }
}

static void show_vibration_fields(Instance* iris, const Ds* ds) {
    using namespace ImGui;

    static const char* motors[] = { "Small motor", "Large motor" };

    imgui::section(iris, "Vibration");

    if (!begin_fields("##vibration"))
        return;

    for (int motor = 0; motor < 2; motor++) {
        int index = -1;

        for (int i = 0; i < 2; i++) {
            if (ds->vibration[i] == motor) {
                index = i;
            }
        }

        field_label(motors[motor]);

        if (index < 0) {
            TextDisabled("Not mapped");

            continue;
        }

        char buf[8];

        snprintf(buf, sizeof(buf), "%02x", ds->motor[index]);

        PushFont(iris->ui.font_small_code);
        level_bar(ds->motor[index] / 255.0f, std::max(1.0f, GetContentRegionAvail().x), buf, imgui::BADGE_VIOLET);
        PopFont();
    }

    field(iris, "Mapping", "%02x %02x", ds->vibration[0] & 0xff, ds->vibration[1] & 0xff);

    EndTable();
}

static void show_slot(Instance* iris, int slot) {
    using namespace ImGui;

    const Ds* ds = iris->input.ds[slot];

    if (!ds) {
        const bool remote = iris->input.rm[slot] != nullptr;

        imgui::TextDisabledCentered("%s", remote ? "DVD Remote receiver connected" : "No controller connected");

        return;
    }

    ImGuiTableFlags flags = ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_NoSavedSettings;

    if (BeginTable("##pad", 3, flags)) {
        TableSetupColumn("##diagram", ImGuiTableColumnFlags_WidthFixed, PAD_DISPLAY_WIDTH);
        TableSetupColumn("##controller", ImGuiTableColumnFlags_WidthStretch);
        TableSetupColumn("##input", ImGuiTableColumnFlags_WidthStretch);

        TableNextRow();

        TableSetColumnIndex(0);
        show_pad(iris, ds, PAD_DISPLAY_WIDTH);

        TableSetColumnIndex(1);
        show_controller_fields(iris, ds, slot);

        TableSetColumnIndex(2);
        show_input_fields(iris, ds, slot);

        EndTable();
    }

    if (BeginChild("##pad_footer", ImVec2(0.0f, 0.0f), ImGuiChildFlags_Borders)) {
        if (BeginTable("##paddetails", 3, flags | ImGuiTableFlags_SizingStretchSame)) {
            TableNextRow();

            TableSetColumnIndex(0);
            show_stick_fields(iris, ds);

            TableSetColumnIndex(1);
            show_pressure_fields(iris, ds);

            TableSetColumnIndex(2);
            show_vibration_fields(iris, ds);

            EndTable();
        }
    }

    EndChild();
}

bool PadDebugger::begin() {
    ImGui::SetNextWindowSizeConstraints(ImVec2(940, 580), ImVec2(FLT_MAX, FLT_MAX));

    return Applet::begin();
}

void PadDebugger::on_render() {
    using namespace ImGui;

    // Note: The emulation thread rounds towards zero to match
    //       the EE, printf honors that so we'd be truncating
    //       every value we display
    int rounding = std::fegetround();

    std::fesetround(FE_TONEAREST);

    if (BeginTabBar("##padtabbar")) {
        if (imgui::BeginTabItem("Slot 1")) {
            show_slot(iris, 0);

            EndTabItem();
        }

        if (imgui::BeginTabItem("Slot 2")) {
            show_slot(iris, 1);

            EndTabItem();
        }

        EndTabBar();
    }

    std::fesetround(rounding);
}

}

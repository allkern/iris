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

#include <cstdarg>
#include <cstdio>

#include "iris.hpp"
#include "widgets.hpp"

#include "imgui_internal.h"

namespace iris::widgets {

void token(const char* text, bool on, const ImVec4& color) {
    using namespace ImGui;

    if (on) {
        TextColored(color, "%s", text);
    } else {
        TextDisabled("%s", text);
    }
}

static float tokens_offset = 0.0f;

void tokens_begin(Instance* iris) {
    using namespace ImGui;

    float line_height = GetTextLineHeight();

    PushFont(iris->ui.font_small_code);
    PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(GetStyle().ItemSpacing.x * 0.75f, GetStyle().ItemSpacing.y));

    tokens_offset = IM_ROUND((line_height - GetTextLineHeight()) * 0.5f);

    GetCurrentWindow()->DC.CurrLineTextBaseOffset += tokens_offset;
}

void tokens_end() {
    using namespace ImGui;

    GetCurrentWindow()->DC.PrevLineTextBaseOffset -= tokens_offset;

    PopStyleVar();
    PopFont();
}

void level_bar(float level, float width, const char* overlay, const ImVec4& color, float marker) {
    using namespace ImGui;

    float height = GetTextLineHeight();
    float rounding = 2.0f; // GetStyle().FrameRounding;

    ImVec2 min = GetCursorScreenPos();
    ImVec2 max(min.x + width, min.y + height);

    Dummy(ImVec2(width, height));

    ImDrawList* draw_list = GetWindowDrawList();

    ImVec4 fill = color;

    fill.w *= 0.55f;

    draw_list->AddRectFilled(min, max, GetColorU32(ImGuiCol_FrameBg), rounding);

    if (level > 0.0f) {
        draw_list->AddRectFilled(min, ImVec2(min.x + width * level, max.y), GetColorU32(fill), rounding);
    }

    if (marker >= 0.0f) {
        float x = IM_ROUND(min.x + (width - 2.0f) * marker);

        draw_list->AddRectFilled(ImVec2(x, min.y), ImVec2(x + 2.0f, max.y), GetColorU32(ImGuiCol_Text, 0.6f));
    }

    ImVec2 size = CalcTextSize(overlay);

    draw_list->AddText(ImVec2(min.x + (width - size.x) * 0.5f, min.y + (height - size.y) * 0.5f), GetColorU32(ImGuiCol_Text), overlay);
}

bool begin_fields(const char* id) {
    using namespace ImGui;

    if (!BeginTable(id, 2, ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_NoSavedSettings)) {
        return false;
    }

    TableSetupColumn("##key", ImGuiTableColumnFlags_WidthFixed);
    TableSetupColumn("##value", ImGuiTableColumnFlags_WidthStretch);

    return true;
}

void field_label(const char* label) {
    using namespace ImGui;

    TableNextRow();
    TableSetColumnIndex(0);
    TextDisabled("%s", label);
    TableSetColumnIndex(1);
}

void field(Instance* iris, const char* label, const char* fmt, ...) {
    using namespace ImGui;

    field_label(label);

    va_list args;

    va_start(args, fmt);

    PushFont(iris->ui.font_code);
    TextV(fmt, args);
    PopFont();

    va_end(args);
}

void field_note(const char* fmt, ...) {
    using namespace ImGui;

    char buf[128];

    va_list args;

    va_start(args, fmt);
    vsnprintf(buf, sizeof(buf), fmt, args);
    va_end(args);

    SameLine();
    TextDisabled("%s", buf);
}

void table_header(const char* label, const char* tooltip) {
    using namespace ImGui;

    TableHeader(label);

    const bool has_tooltip = tooltip && IsItemHovered(ImGuiHoveredFlags_DelayShort);

    if (has_tooltip) {
        SetTooltip("%s", tooltip);
    }
}

}

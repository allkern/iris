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
#include <cstdarg>
#include <cstring>
#include <cstdio>
#include <iterator>

#include "iris.hpp"

#include "res/IconsMaterialSymbols.h"
#include "ps2.hpp"
#include "imgui_internal.h"

namespace iris {

static constexpr int ENVELOPE_HISTORY = 256;
static constexpr int PHASE_OFF = 4;

struct VoiceSelection {
    int voice = -1;
    float envelope[ENVELOPE_HISTORY] = {};
};

static VoiceSelection selection[2];
static int core_page[2] = { 0, 0 };
static float footer_height = 330.0f;

static const char* phase_names[] = {
    "Attack",
    "Decay",
    "Sustain",
    "Release",
    "Off"
};

static const char* page_names[] = {
    "Voices",
    "Registers",
    "Reverb"
};

static const char* dma_mode_names[] = {
    "Off",
    "Manual write",
    "DMA write",
    "DMA read"
};

static int get_voice_phase(const spu2::Voice* v) {
    const bool is_stopped = !v->playing || (v->adsr_phase < 0) || (v->adsr_phase >= PHASE_OFF);

    if (is_stopped)
        return PHASE_OFF;

    return v->adsr_phase;
}

static ImVec4 get_phase_color(int phase) {
    switch (phase) {
        case 0: return imgui::BADGE_GREEN;
        case 1: return imgui::BADGE_AMBER;
        case 2: return imgui::BADGE_SKY;
        case 3: return imgui::BADGE_VIOLET;
    }

    return ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled);
}

static double get_pitch_hz(uint16_t pitch) {
    return pitch * 48000.0 / 4096.0;
}

static float get_volume_percent(int16_t volume) {
    return volume * 100.0f / 32768.0f;
}

static void format_volume(char* buf, size_t size, uint16_t reg) {
    const bool is_sweep = (reg & 0x8000) != 0;

    if (!is_sweep) {
        snprintf(buf, size, "Fixed %+.1f%%", get_volume_percent((int16_t)(reg << 1)));

        return;
    }

    const bool is_decrease = (reg & 0x2000) != 0;

    int step = is_decrease ? (-8 + (reg & 3)) : (7 - (reg & 3));

    snprintf(buf, size, "Sweep %s %s%s, shift %d, step %+d",
        (reg & 0x4000) ? "exp" : "lin",
        is_decrease ? "dec" : "inc",
        (reg & 0x1000) ? " inverted" : "",
        (reg >> 2) & 0x1f,
        step
    );
}

static uint32_t get_mute_mask(Instance* iris, int c) {
    const bool* mute = c ? iris->audio.core1_mute : iris->audio.core0_mute;

    int solo = c ? iris->audio.core1_solo : iris->audio.core0_solo;

    const bool is_any_solo = (iris->audio.core0_solo >= 0) || (iris->audio.core1_solo >= 0);

    if (is_any_solo) {
        uint32_t mask = 0xffffff;

        if (solo >= 0)
            mask &= ~(1u << solo);

        return mask;
    }

    uint32_t mask = 0;

    for (int i = 0; i < 24; i++) {
        if (mute[i])
            mask |= 1u << i;
    }

    return mask;
}

static void clear_mutes(Instance* iris) {
    for (int i = 0; i < 24; i++) {
        iris->audio.core0_mute[i] = false;
        iris->audio.core1_mute[i] = false;
    }

    iris->audio.core0_solo = -1;
    iris->audio.core1_solo = -1;
}

static void select_voice(int c, int voice) {
    VoiceSelection* sel = &selection[c];

    if (sel->voice == voice)
        return;

    sel->voice = voice;

    std::fill(std::begin(sel->envelope), std::end(sel->envelope), 0.0f);
}

static void token(const char* text, bool on, const ImVec4& color) {
    using namespace ImGui;

    if (on) {
        TextColored(color, "%s", text);
    } else {
        TextDisabled("%s", text);
    }
}

static float tokens_offset = 0.0f;

static void tokens_begin(Instance* iris) {
    using namespace ImGui;

    float line_height = GetTextLineHeight();

    PushFont(iris->ui.font_small_code);
    PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(GetStyle().ItemSpacing.x * 0.75f, GetStyle().ItemSpacing.y));

    tokens_offset = IM_ROUND((line_height - GetTextLineHeight()) * 0.5f);

    GetCurrentWindow()->DC.CurrLineTextBaseOffset += tokens_offset;
}

static void tokens_end() {
    using namespace ImGui;

    GetCurrentWindow()->DC.PrevLineTextBaseOffset -= tokens_offset;

    PopStyleVar();
    PopFont();
}

static bool icon_toggle(const char* id, const char* icon, bool active, const ImVec4& color, const char* tooltip) {
    using namespace ImGui;

    ImVec4 col = active ? color : GetStyleColorVec4(ImGuiCol_TextDisabled);

    if (!active)
        col.w *= 0.45f;

    PushID(id);
    PushStyleColor(ImGuiCol_Text, col);

    bool pressed = Selectable(icon, false, ImGuiSelectableFlags_None, CalcTextSize(icon));

    PopStyleColor();
    PopID();

    if (IsItemHovered(ImGuiHoveredFlags_DelayNormal))
        SetTooltip("%s", tooltip);

    return pressed;
}

static int voice_bit_grid(const char* id, uint32_t bits, const ImVec4& color) {
    using namespace ImGui;

    float line = GetTextLineHeight();
    float cell = line * 0.72f;
    float gap = 2.0f;
    float group_gap = 7.0f;
    float width = 24.0f * cell + 23.0f * gap + 2.0f * (group_gap - gap);

    ImVec2 origin = GetCursorScreenPos();

    InvisibleButton(id, ImVec2(width, line));

    const bool is_hovered = IsItemHovered();
    const bool is_clicked = IsItemClicked();

    ImDrawList* draw_list = GetWindowDrawList();

    ImU32 on = GetColorU32(color);
    ImU32 off = GetColorU32(ImGuiCol_FrameBg);
    ImU32 outline = GetColorU32(ImGuiCol_Border);

    float y = origin.y + (line - cell) * 0.5f;

    int hovered = -1;

    for (int i = 0; i < 24; i++) {
        float x = origin.x + i * (cell + gap) + (i / 8) * (group_gap - gap);

        ImVec2 min(x, y);
        ImVec2 max(x + cell, y + cell);

        const bool is_set = (bits >> i) & 1;

        draw_list->AddRectFilled(min, max, is_set ? on : off, 2.0f);

        if (!is_set)
            draw_list->AddRect(min, max, outline, 2.0f);

        const bool is_cell_hovered = is_hovered && IsMouseHoveringRect(ImVec2(x - gap * 0.5f, origin.y), ImVec2(x + cell + gap * 0.5f, origin.y + line));

        if (is_cell_hovered)
            hovered = i;
    }

    if (hovered >= 0)
        SetTooltip("Voice %d: %s", hovered, ((bits >> hovered) & 1) ? "set" : "clear");

    if (is_clicked && (hovered >= 0))
        return hovered;

    return -1;
}

static void level_bar(float level, float width, const char* overlay, const ImVec4& color) {
    using namespace ImGui;

    float height = GetTextLineHeight();
    float rounding = GetStyle().FrameRounding;

    ImVec2 min = GetCursorScreenPos();
    ImVec2 max(min.x + width, min.y + height);

    Dummy(ImVec2(width, height));

    ImDrawList* draw_list = GetWindowDrawList();

    ImVec4 fill = color;

    fill.w *= 0.55f;

    draw_list->AddRectFilled(min, max, GetColorU32(ImGuiCol_FrameBg), rounding);

    if (level > 0.0f)
        draw_list->AddRectFilled(min, ImVec2(min.x + width * level, max.y), GetColorU32(fill), rounding);

    ImVec2 size = CalcTextSize(overlay);

    draw_list->AddText(ImVec2(min.x + (width - size.x) * 0.5f, min.y + (height - size.y) * 0.5f), GetColorU32(ImGuiCol_Text), overlay);
}

static bool begin_fields(const char* id) {
    using namespace ImGui;

    if (!BeginTable(id, 2, ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_NoSavedSettings))
        return false;

    TableSetupColumn("##key", ImGuiTableColumnFlags_WidthFixed);
    TableSetupColumn("##value", ImGuiTableColumnFlags_WidthStretch);

    return true;
}

static void field_label(const char* label) {
    using namespace ImGui;

    TableNextRow();
    TableSetColumnIndex(0);
    TextDisabled("%s", label);
    TableSetColumnIndex(1);
}

static void field(Instance* iris, const char* label, const char* fmt, ...) {
    using namespace ImGui;

    field_label(label);

    va_list args;

    va_start(args, fmt);

    PushFont(iris->ui.font_code);
    TextV(fmt, args);
    PopFont();

    va_end(args);
}

static void field_note(const char* fmt, ...) {
    using namespace ImGui;

    char buf[128];

    va_list args;

    va_start(args, fmt);
    vsnprintf(buf, sizeof(buf), fmt, args);
    va_end(args);

    SameLine();
    TextDisabled("%s", buf);
}

static void table_header(const char* label, const char* tooltip) {
    using namespace ImGui;

    TableHeader(label);

    const bool has_tooltip = tooltip && IsItemHovered(ImGuiHoveredFlags_DelayShort);

    if (has_tooltip)
        SetTooltip("%s", tooltip);
}

static void show_voice_table(Instance* iris, spu2::Spu2* spu2, int c, float height) {
    using namespace ImGui;

    const spu2::Core* core = &spu2->c[c];

    bool* mute = c ? iris->audio.core1_mute : iris->audio.core0_mute;
    int* solo = c ? &iris->audio.core1_solo : &iris->audio.core0_solo;

    static const char* headers[] = {
        "Voice", "", "Phase", "ENVX", "PITCH", "Rate", "VOLL", "VOLR", "SSA", "LSAX", "NAX", "Mix", "Flags"
    };

    static const char* tooltips[] = {
        nullptr,
        "Mute / solo (debug only)",
        "ADSR envelope phase",
        "Current envelope level",
        "Raw pitch register",
        "Effective sample rate",
        "Left volume register",
        "Right volume register",
        "Start address",
        "Loop start address",
        "Next (current block) address",
        "VMIX routing: D = dry, E = wet (effect), L/R",
        "PM = pitch modulation, NS = noise, END = ENDX"
    };

    ImGuiTableFlags flags =
        ImGuiTableFlags_RowBg |
        ImGuiTableFlags_ScrollY |
        ImGuiTableFlags_ScrollX |
        ImGuiTableFlags_BordersInnerV |
        ImGuiTableFlags_Resizable |
        ImGuiTableFlags_SizingFixedFit;

    char id[] = "##spu2voicesX";

    id[12] = '0' + c;

    if (!BeginTable(id, IM_ARRAYSIZE(headers), flags, ImVec2(0.0f, height)))
        return;

    TableSetupScrollFreeze(1, 1);

    for (int i = 0; i < IM_ARRAYSIZE(headers); i++)
        TableSetupColumn(headers[i]);

    PushFont(iris->ui.font_small_code);

    TableNextRow(ImGuiTableRowFlags_Headers);

    for (int i = 0; i < IM_ARRAYSIZE(headers); i++) {
        TableSetColumnIndex(i);
        table_header(headers[i], tooltips[i]);
    }

    PopFont();

    char buf[96];

    for (int i = 0; i < 24; i++) {
        const spu2::Voice* v = &core->v[i];

        int phase = get_voice_phase(v);

        const bool is_active = phase != PHASE_OFF;
        const bool is_selected = selection[c].voice == i;

        PushID(i);

        TableNextRow();
        TableSetColumnIndex(0);

        PushFont(iris->ui.font_code);

        if (!is_active)
            PushStyleColor(ImGuiCol_Text, GetStyleColorVec4(ImGuiCol_TextDisabled));

        snprintf(buf, sizeof(buf), "Voice %d", i);

        if (Selectable(buf, is_selected, ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowOverlap))
            select_voice(c, is_selected ? -1 : i);

        if (!is_active)
            PopStyleColor();

        TableSetColumnIndex(1);

        PopFont();

        if (icon_toggle("mute", ICON_MS_VOLUME_OFF, mute[i], imgui::BADGE_RED, "Mute"))
            mute[i] = !mute[i];

        SameLine(0.0f, 2.0f);

        if (icon_toggle("solo", ICON_MS_HEADPHONES, *solo == i, imgui::BADGE_AMBER, "Solo"))
            *solo = (*solo == i) ? -1 : i;

        PushFont(iris->ui.font_code);

        TableSetColumnIndex(2);

        PushFont(iris->ui.font_body);

        TextColored(get_phase_color(phase), "%s", phase_names[phase]);

        PopFont();

        TableSetColumnIndex(3);

        float level = std::clamp(v->envx / 32767.0f, 0.0f, 1.0f);

        PushFont(iris->ui.font_small_code);

        snprintf(buf, sizeof(buf), "%04x", v->envx & 0xffff);

        level_bar(level, 80.0f, buf, get_phase_color(phase));

        PopFont();

        TableSetColumnIndex(4);
        Text("%04x", v->pitch);

        TableSetColumnIndex(5);
        Text("%6.0f", get_pitch_hz(v->pitch));

        TableSetColumnIndex(6);
        Text("%04x", v->voll);

        if (IsItemHovered()) {
            format_volume(buf, sizeof(buf), v->voll);
            SetTooltip("%s", buf);
        }

        TableSetColumnIndex(7);
        Text("%04x", v->volr);

        if (IsItemHovered()) {
            format_volume(buf, sizeof(buf), v->volr);
            SetTooltip("%s", buf);
        }

        TableSetColumnIndex(8);
        Text("%05x", v->ssa);

        TableSetColumnIndex(9);
        Text("%05x", v->lsax);

        TableSetColumnIndex(10);
        Text("%05x", v->nax);

        TableSetColumnIndex(11);
        tokens_begin(iris);
        token("DL", (core->vmixl >> i) & 1, imgui::BADGE_BLUE); SameLine();
        token("DR", (core->vmixr >> i) & 1, imgui::BADGE_BLUE); SameLine();
        token("EL", (core->vmixel >> i) & 1, imgui::BADGE_PINK); SameLine();
        token("ER", (core->vmixer >> i) & 1, imgui::BADGE_PINK);
        tokens_end();

        TableSetColumnIndex(12);
        tokens_begin(iris);
        token("PM", (i > 0) && ((core->pmon >> i) & 1), imgui::BADGE_AMBER); SameLine();
        token("NS", (core->non >> i) & 1, imgui::BADGE_ORANGE); SameLine();
        token("END", (core->endx >> i) & 1, imgui::BADGE_RED);
        tokens_end();

        PopFont();

        PopID();
    }

    EndTable();
}

static void show_voice_details(Instance* iris, spu2::Spu2* spu2, int c) {
    using namespace ImGui;

    VoiceSelection* sel = &selection[c];

    if (sel->voice < 0) {
        imgui::TextDisabledCentered("Select a voice to see its details");

        return;
    }

    const spu2::Core* core = &spu2->c[c];
    const spu2::Voice* v = &core->v[sel->voice];

    int i = sel->voice;
    int phase = get_voice_phase(v);

    uint32_t mute_mask = get_mute_mask(iris, c);
    int solo = c ? iris->audio.core1_solo : iris->audio.core0_solo;

    std::memmove(sel->envelope, sel->envelope + 1, (ENVELOPE_HISTORY - 1) * sizeof(float));

    sel->envelope[ENVELOPE_HISTORY - 1] = std::clamp(v->envx / 32767.0f, 0.0f, 1.0f);

    AlignTextToFramePadding();
    PushFont(iris->ui.font_bold);
    Text("CORE%d Voice %d", c, i);
    PopFont();

    SameLine();
    SeparatorEx(ImGuiSeparatorFlags_Vertical);
    SameLine();

    const bool voice_solo = solo == i;
    const bool voice_mute = (mute_mask >> i) & 1;
    const bool voice_pmon = (i > 0) && ((core->pmon >> i) & 1);
    const bool voice_non = (core->non >> i) & 1;
    const bool voice_endx = (core->endx >> i) & 1;

    PushFont(iris->ui.font_code);
    if (voice_solo) Text("Solo"); else TextDisabled("Solo"); SameLine();
    if (voice_mute) Text("Mute"); else TextDisabled("Mute"); SameLine();
    if (voice_pmon) Text("PMON"); else TextDisabled("PMON"); SameLine();
    if (voice_non) Text("NON"); else TextDisabled("NON"); SameLine();
    if (voice_endx) Text("ENDX"); else TextDisabled("ENDX"); SameLine();
    SeparatorEx(ImGuiSeparatorFlags_Vertical);
    SameLine();
    TextColored(get_phase_color(phase), "%s", phase_names[phase]);
    PopFont();

    // imgui::badge(phase_names[phase], get_phase_color(phase));

    // if (solo == i) {
    //     SameLine(); AlignTextToFramePadding();
    //     imgui::badge("Solo", imgui::BADGE_AMBER);
    // } else if ((mute_mask >> i) & 1) {
    //     SameLine(); AlignTextToFramePadding();
    //     imgui::badge("Muted", imgui::BADGE_RED);
    // }

    // if ((i > 0) && ((core->pmon >> i) & 1)) {
    //     SameLine(); AlignTextToFramePadding();
    //     imgui::badge("Pitch mod", imgui::BADGE_AMBER);
    // }

    // if ((core->non >> i) & 1) {
    //     SameLine(); AlignTextToFramePadding();
    //     imgui::badge("Noise", imgui::BADGE_ORANGE);
    // }

    // if ((core->endx >> i) & 1) {
    //     SameLine(); AlignTextToFramePadding();
    //     imgui::badge("ENDX", imgui::BADGE_RED);
    // }

    char buf[96];

    ImGuiTableFlags flags = ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_NoSavedSettings;

    if (!BeginTable("##voicedetails", 4, flags))
        return;

    TableSetupColumn("##sample", ImGuiTableColumnFlags_WidthStretch, 1.1f);
    TableSetupColumn("##pitch", ImGuiTableColumnFlags_WidthStretch, 1.1f);
    TableSetupColumn("##envelope", ImGuiTableColumnFlags_WidthStretch, 1.4f);
    TableSetupColumn("##routing", ImGuiTableColumnFlags_WidthStretch, 0.8f);

    TableNextRow();

    TableSetColumnIndex(0);

    imgui::section(iris, "Sample");

    if (begin_fields("##sample")) {
        uint32_t block = v->nax & 0xffff8;
        uint16_t header = spu2->ram[v->nax & 0xfffff];

        field(iris, "SSA", "%05x", v->ssa);
        field(iris, "LSAX", "%05x", v->lsax);
        field_note("%s", v->loop_addr_specified ? "set by game" : "from block");
        field(iris, "NAX", "%05x", v->nax);
        field(iris, "Block", "%05x", block);
        field_note("+%u", std::min(v->counter >> 12, 27u));
        field(iris, "Header", "%04x", header);
        field_note("sh %d, flt %d", header & 0xf, (header >> 4) & 7);

        field_label("Flags");
        tokens_begin(iris);
        token("START", (header >> 10) & 1, imgui::BADGE_GREEN); SameLine();
        token("LOOP", (header >> 9) & 1, imgui::BADGE_SKY); SameLine();
        token("END", (header >> 8) & 1, imgui::BADGE_RED);
        tokens_end();

        field_label("IRQA");
        tokens_begin(iris);

        for (int k = 0; k < 2; k++) {
            const bool is_in_block = (spu2->c[k].irqa >= v->nax) && (spu2->c[k].irqa < v->nax + 8);

            snprintf(buf, sizeof(buf), "CORE%d", k);

            if (k)
                SameLine();

            token(buf, is_in_block, imgui::BADGE_RED);
        }

        tokens_end();

        EndTable();
    }

    TableSetColumnIndex(1);

    imgui::section(iris, "Pitch & volume");

    if (begin_fields("##pitch")) {
        field(iris, "PITCH", "%04x", v->pitch);
        field_note("%.0f Hz, x%.3f", get_pitch_hz(v->pitch), v->pitch / 4096.0);

        format_volume(buf, sizeof(buf), v->voll);
        field(iris, "VOLL", "%04x", v->voll);
        field_note("%s", buf);

        format_volume(buf, sizeof(buf), v->volr);
        field(iris, "VOLR", "%04x", v->volr);
        field_note("%s", buf);

        field(iris, "VOLXL", "%04x", v->volxl);
        field_note("%+.1f%%", get_volume_percent((int16_t)v->volxl));

        field(iris, "VOLXR", "%04x", v->volxr);
        field_note("%+.1f%%", get_volume_percent((int16_t)v->volxr));

        EndTable();
    }

    TableSetColumnIndex(2);

    imgui::section(iris, "Envelope");

    if (begin_fields("##envelope")) {
        const bool is_sustain_decrease = (v->adsr2 >> 14) & 1;

        int attack_step = 7 - ((v->adsr1 >> 8) & 3);
        int sustain_step = is_sustain_decrease ? (-8 + ((v->adsr2 >> 6) & 3)) : (7 - ((v->adsr2 >> 6) & 3));

        field(iris, "ADSR1", "%04x", v->adsr1);
        field(iris, "ADSR2", "%04x", v->adsr2);

        field_label("Attack");
        Text("%s, shift %d, step %+d", (v->adsr1 >> 15) ? "exp" : "lin", (v->adsr1 >> 10) & 0x1f, attack_step);

        field_label("Decay");
        Text("exp, shift %d", (v->adsr1 >> 4) & 0xf);

        field_label("Level");
        Text("%04x", ((v->adsr1 & 0xf) + 1) * 0x800);

        field_label("Sustain");
        Text("%s %s, shift %d, step %+d",
            (v->adsr2 >> 15) ? "exp" : "lin",
            is_sustain_decrease ? "dec" : "inc",
            (v->adsr2 >> 8) & 0x1f,
            sustain_step
        );

        field_label("Release");
        Text("%s, shift %d", ((v->adsr2 >> 5) & 1) ? "exp" : "lin", v->adsr2 & 0x1f);

        field(iris, "ENVX", "%04x", v->envx & 0xffff);
        field_note("%.1f%%", v->envx * 100.0f / 32767.0f);

        field_label("Rate");
        Text("%+d every %d samples, next in %d", v->adsr_pending_step, v->adsr_cycles_reload, v->adsr_cycles);

        EndTable();
    }

    TableSetColumnIndex(3);

    imgui::section(iris, "Routing");

    if (begin_fields("##routing")) {
        field_label("Dry");
        tokens_begin(iris);
        token("L", (core->vmixl >> i) & 1, imgui::BADGE_BLUE); SameLine();
        token("R", (core->vmixr >> i) & 1, imgui::BADGE_BLUE);
        tokens_end();

        field_label("Wet");
        tokens_begin(iris);
        token("L", (core->vmixel >> i) & 1, imgui::BADGE_PINK); SameLine();
        token("R", (core->vmixer >> i) & 1, imgui::BADGE_PINK);
        tokens_end();

        field_label("KON");
        token((core->kon >> i) & 1 ? "set" : "clear", (core->kon >> i) & 1, imgui::BADGE_GREEN);

        field_label("ENDX");
        token((core->endx >> i) & 1 ? "set" : "clear", (core->endx >> i) & 1, imgui::BADGE_RED);

        EndTable();
    }

    float plot_width = GetContentRegionAvail().x;
    float plot_height = std::max(40.0f, GetContentRegionAvail().y - GetStyle().ItemSpacing.y);

    PushStyleColor(ImGuiCol_PlotLines, get_phase_color(phase));
    PlotLines("##envplot", sel->envelope, ENVELOPE_HISTORY, 0, "ENVX", 0.0f, 1.0f, ImVec2(plot_width, std::min(plot_height, 80.0f)));
    PopStyleColor();

    EndTable();
}

static void show_voices_page(Instance* iris, spu2::Spu2* spu2, int c) {
    using namespace ImGui;

    float avail = GetContentRegionAvail().y;

    footer_height = std::clamp(footer_height, 120.0f, std::max(140.0f, avail - 140.0f));

    float table_height = avail - footer_height - GetStyle().ItemSpacing.y;

    show_voice_table(iris, spu2, c, table_height);

    float width = GetContentRegionAvail().x;

    imgui::splitter("##spu2_split", false, imgui::splitter_at_cursor(false), &table_height, &footer_height, 140.0f, 120.0f, width);

    if (BeginChild("##spu2_footer", ImVec2(0.0f, 0.0f), ImGuiChildFlags_Borders))
        show_voice_details(iris, spu2, c);

    EndChild();
}

static void volume_cell(Instance* iris, uint16_t reg, bool is_sweep_capable) {
    using namespace ImGui;

    char buf[96];

    if (is_sweep_capable) {
        format_volume(buf, sizeof(buf), reg);
    } else {
        snprintf(buf, sizeof(buf), "%+.1f%%", get_volume_percent((int16_t)reg));
    }

    PushFont(iris->ui.font_code);
    Text("%04x", reg);
    PopFont();

    SameLine();
    TextDisabled("%s", buf);
}

static void show_volume_registers(Instance* iris, const spu2::Core* core, int c) {
    using namespace ImGui;

    imgui::section(iris, "Volumes");

    ImGuiTableFlags flags = ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_NoSavedSettings;

    if (!BeginTable("##volumes", 3, flags))
        return;

    TableSetupColumn("Register", ImGuiTableColumnFlags_WidthFixed);
    TableSetupColumn("Left");
    TableSetupColumn("Right");

    PushFont(iris->ui.font_small_code);
    TableHeadersRow();
    PopFont();

    struct Row {
        const char* name;
        const char* tooltip;
        uint16_t l;
        uint16_t r;
        bool is_sweep_capable;
    };

    Row rows[] = {
        { "MVOL", "Master volume", core->mvoll, core->mvolr, true },
        { "MVOLX", "Current master volume", core->mvolxl, core->mvolxr, false },
        { "EVOL", "Effect (reverb) return volume", core->evoll, core->evolr, true },
        { "AVOL", c ? "Core input (CORE0 output) volume" : "Core input volume (unused on CORE0)", core->avoll, core->avolr, false },
        { "BVOL", "MEMIN (ADMA) input volume", core->bvoll, core->bvolr, false },
    };

    for (const Row& row : rows) {
        TableNextRow();

        TableSetColumnIndex(0);
        Text("%s", row.name);

        if (IsItemHovered(ImGuiHoveredFlags_DelayShort))
            SetTooltip("%s", row.tooltip);

        TableSetColumnIndex(1);
        volume_cell(iris, row.l, row.is_sweep_capable);

        TableSetColumnIndex(2);
        volume_cell(iris, row.r, row.is_sweep_capable);
    }

    EndTable();
}

static void show_voice_mask_registers(Instance* iris, spu2::Spu2* spu2, int c) {
    using namespace ImGui;

    const spu2::Core* core = &spu2->c[c];

    imgui::section(iris, "Voice masks");

    ImGuiTableFlags flags = ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_NoSavedSettings;

    if (!BeginTable("##masks", 3, flags))
        return;

    struct Row {
        const char* name;
        const char* tooltip;
        uint32_t bits;
        ImVec4 color;
    };

    Row rows[] = {
        { "KON", "Key on (last written)", core->kon, imgui::BADGE_GREEN },
        { "ENDX", "Voice reached a block with the END flag", core->endx, imgui::BADGE_RED },
        { "VMIXL", "Dry output, left", core->vmixl, imgui::BADGE_BLUE },
        { "VMIXR", "Dry output, right", core->vmixr, imgui::BADGE_BLUE },
        { "VMIXEL", "Wet (effect) output, left", core->vmixel, imgui::BADGE_PINK },
        { "VMIXER", "Wet (effect) output, right", core->vmixer, imgui::BADGE_PINK },
        { "PMON", "Pitch modulation by the previous voice", core->pmon, imgui::BADGE_AMBER },
        { "NON", "Noise generator", core->non, imgui::BADGE_ORANGE },
        { "Muted", "Debugger mute/solo mask (not a register)", get_mute_mask(iris, c), imgui::BADGE_VIOLET },
    };

    for (const Row& row : rows) {
        TableNextRow();

        TableSetColumnIndex(0);
        Text("%s", row.name);

        if (IsItemHovered(ImGuiHoveredFlags_DelayShort))
            SetTooltip("%s", row.tooltip);

        TableSetColumnIndex(1);
        PushFont(iris->ui.font_code);
        Text("%06x", row.bits & 0xffffff);
        PopFont();

        TableSetColumnIndex(2);

        int clicked = voice_bit_grid(row.name, row.bits, row.color);

        if (clicked >= 0) {
            select_voice(c, clicked);

            core_page[c] = 0;
        }
    }

    EndTable();
}

static void show_control_registers(Instance* iris, spu2::Spu2* spu2, int c) {
    using namespace ImGui;

    const spu2::Core* core = &spu2->c[c];

    imgui::section(iris, "Control");

    if (begin_fields("##control")) {
        field(iris, "IRQA", "%05x", core->irqa);
        field_note("%s", (core->attr & 0x40) ? "enabled" : "disabled");
        field(iris, "TSA", "%05x", core->tsa);
        field(iris, "ESA", "%05x", core->esa);
        field(iris, "EEA", "%05x", core->eea);

        field(iris, "ATTR", "%04x", core->attr);
        SameLine();
        tokens_begin(iris);
        token("IRQ", (core->attr >> 6) & 1, imgui::BADGE_RED); SameLine();
        token("FX", (core->attr >> 7) & 1, imgui::BADGE_PINK);
        tokens_end();
        SameLine();
        TextDisabled("%s, noise clock %02x", dma_mode_names[(core->attr >> 4) & 3], (core->attr >> 8) & 0x3f);

        field(iris, "STAT", "%04x", core->stat);
        SameLine();
        tokens_begin(iris);
        token("READY", (core->stat >> 7) & 1, imgui::BADGE_GREEN); SameLine();
        token("BUSY", (core->stat >> 10) & 1, imgui::BADGE_AMBER);
        tokens_end();

        field(iris, "CTRL", "%04x", core->ctrl);
        field(iris, "DATA", "%04x", core->data);

        field(iris, "ADMAS", "%04x", core->admas);
        SameLine();
        tokens_begin(iris);
        token("CORE0", core->admas & 1, imgui::BADGE_SKY); SameLine();
        token("CORE1", (core->admas >> 1) & 1, imgui::BADGE_SKY);
        tokens_end();

        EndTable();
    }
}

static void show_mmix_register(Instance* iris, const spu2::Core* core, int c) {
    using namespace ImGui;

    imgui::section(iris, "MMIX");

    Text("Raw:"); SameLine();
    PushFont(iris->ui.font_code);
    Text("%04x", core->mmix);
    PopFont();

    ImGuiTableFlags flags = ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_NoSavedSettings;

    if (!BeginTable("##mmix", 5, flags))
        return;

    TableSetupColumn("Source");
    TableSetupColumn("Dry L");
    TableSetupColumn("Dry R");
    TableSetupColumn("Wet L");
    TableSetupColumn("Wet R");

    PushFont(iris->ui.font_small_code);
    TableHeadersRow();
    PopFont();

    struct Row {
        const char* name;
        int base;
    };

    Row rows[] = {
        { c ? "CORE0 output" : "Core input", 0 },
        { "MEMIN (ADMA)", 4 },
        { "Voices", 8 },
    };

    for (const Row& row : rows) {
        TableNextRow();

        TableSetColumnIndex(0);
        Text("%s", row.name);

        for (int k = 0; k < 4; k++) {
            int bit = row.base + 3 - k;

            const bool is_set = (core->mmix >> bit) & 1;

            TableSetColumnIndex(1 + k);

            if (is_set) {
                TextColored(imgui::BADGE_GREEN, ICON_MS_CHECK);
            } else {
                TextDisabled("-");
            }

            if (IsItemHovered(ImGuiHoveredFlags_DelayShort))
                SetTooltip("Bit %d", bit);
        }
    }

    EndTable();
}

static void show_adma_state(Instance* iris, spu2::Spu2* spu2, int c) {
    using namespace ImGui;

    const spu2::Core* core = &spu2->c[c];

    imgui::section(iris, "ADMA");

    if (!begin_fields("##adma"))
        return;

    const bool is_running = (core->admas & (1 << c)) != 0;
    const bool is_streaming = core->memin_write_addr >= 0x400;

    uint32_t ring_write = core->adma_write.load(std::memory_order_relaxed);
    uint32_t ring_read = core->adma_read.load(std::memory_order_relaxed);

    field_label("State");
    tokens_begin(iris);
    token("ADMAS", is_running, imgui::BADGE_SKY); SameLine();
    token("STREAMING", is_streaming, imgui::BADGE_GREEN); SameLine();
    token("HIFI", core->adma_hifi, imgui::BADGE_VIOLET);
    tokens_end();

    field(iris, "MEMIN write", "%08x", core->memin_write_addr);
    field(iris, "MEMIN read", "%08x", core->memin_read_addr);
    field(iris, "MEMOUT", "%03x", core->cb_memout_addr);
    field(iris, "Ring", "%u / %u", ring_write - ring_read, core->adma_buffer_max_size);
    field(iris, "Fill", "%u", core->adma_fill);

    EndTable();
}

static void show_registers_page(Instance* iris, spu2::Spu2* spu2, int c) {
    using namespace ImGui;

    const spu2::Core* core = &spu2->c[c];

    if (!BeginChild("##spu2_regs"))  {
        EndChild();

        return;
    }

    show_volume_registers(iris, core, c);
    show_voice_mask_registers(iris, spu2, c);

    ImGuiTableFlags flags = ImGuiTableFlags_SizingStretchSame | ImGuiTableFlags_NoSavedSettings;

    if (BeginTable("##regs_columns", 2, flags)) {
        TableNextRow();

        TableSetColumnIndex(0);
        show_control_registers(iris, spu2, c);

        TableSetColumnIndex(1);
        show_mmix_register(iris, core, c);
        show_adma_state(iris, spu2, c);

        EndTable();
    }

    EndChild();
}

static void coefficient_field(Instance* iris, const char* name, uint16_t value) {
    field(iris, name, "%04x", value);
    field_note("%+.4f", (int16_t)value / 32768.0f);
}

static void show_reverb_page(Instance* iris, spu2::Spu2* spu2, int c) {
    using namespace ImGui;

    const spu2::Core* core = &spu2->c[c];

    if (!BeginChild("##spu2_reverb")) {
        EndChild();

        return;
    }

    imgui::section(iris, "Work area");

    if (begin_fields("##reverb_area")) {
        uint32_t start = core->esa & 0x3fffff;
        uint32_t end = (core->eea & 0x3fffff) | 0xffff;

        field_label("State");
        token((core->attr >> 7) & 1 ? "Enabled" : "Disabled", (core->attr >> 7) & 1, imgui::BADGE_GREEN);

        field(iris, "ESA", "%05x", core->esa);
        field(iris, "EEA", "%05x", core->eea);
        field(iris, "Size", "%05x", end > start ? end - start + 1 : 0);
        field(iris, "Output", "%+6d  %+6d", core->reverb_out_l, core->reverb_out_r);

        EndTable();
    }

    ImGuiTableFlags flags = ImGuiTableFlags_SizingStretchSame | ImGuiTableFlags_NoSavedSettings;

    if (!BeginTable("##reverb_columns", 2, flags)) {
        EndChild();

        return;
    }

    TableNextRow();
    TableSetColumnIndex(0);

    imgui::section(iris, "Addresses");

    if (begin_fields("##reverb_addr")) {
        struct Pair {
            const char* name;
            uint32_t a;
            uint32_t b;
        };

        Pair pairs[] = {
            { "FB_SRC A/B", core->fb_src_a, core->fb_src_b },
            { "IIR_DEST_A", core->iir_dest_a0, core->iir_dest_a1 },
            { "ACC_SRC_A", core->acc_src_a0, core->acc_src_a1 },
            { "ACC_SRC_B", core->acc_src_b0, core->acc_src_b1 },
            { "IIR_SRC_A", core->iir_src_a0, core->iir_src_a1 },
            { "IIR_DEST_B", core->iir_dest_b0, core->iir_dest_b1 },
            { "ACC_SRC_C", core->acc_src_c0, core->acc_src_c1 },
            { "ACC_SRC_D", core->acc_src_d0, core->acc_src_d1 },
            { "IIR_SRC_B", core->iir_src_b0, core->iir_src_b1 },
            { "MIX_DEST_A", core->mix_dest_a0, core->mix_dest_a1 },
            { "MIX_DEST_B", core->mix_dest_b0, core->mix_dest_b1 },
        };

        for (const Pair& pair : pairs)
            field(iris, pair.name, "%05x  %05x", pair.a, pair.b);

        EndTable();
    }

    TableSetColumnIndex(1);

    imgui::section(iris, "Coefficients");

    if (begin_fields("##reverb_coef")) {
        coefficient_field(iris, "IIR_ALPHA", core->iir_alpha);
        coefficient_field(iris, "ACC_COEF_A", core->acc_coef_a);
        coefficient_field(iris, "ACC_COEF_B", core->acc_coef_b);
        coefficient_field(iris, "ACC_COEF_C", core->acc_coef_c);
        coefficient_field(iris, "ACC_COEF_D", core->acc_coef_d);
        coefficient_field(iris, "IIR_COEF", core->iir_coef);
        coefficient_field(iris, "FB_ALPHA", core->fb_alpha);
        coefficient_field(iris, "FB_X", core->fb_x);
        coefficient_field(iris, "IN_COEF_L", core->in_coef_l);
        coefficient_field(iris, "IN_COEF_R", core->in_coef_r);

        EndTable();
    }

    EndTable();

    EndChild();
}

static void show_core_toolbar(Instance* iris, spu2::Spu2* spu2, int c) {
    using namespace ImGui;

    const spu2::Core* core = &spu2->c[c];

    char id[] = "##spu2pageX";

    id[10] = '0' + c;

    imgui::segmented(id, &core_page[c], page_names, IM_ARRAYSIZE(page_names), 84.0f);

    int active = 0;

    for (int i = 0; i < 24; i++) {
        if (get_voice_phase(&core->v[i]) != PHASE_OFF)
            active++;
    }

    // imgui::badge(buf, active ? imgui::BADGE_GREEN : GetStyleColorVec4(ImGuiCol_TextDisabled));

    const bool core_adma = (core->admas & (1 << c)) != 0;
    const bool core_fx = (core->attr >> 7) & 1;
    const bool core_irq = (core->attr >> 6) & 1;
    const bool core_irq_pending = (spu2->spdif_irq >> (2 + c)) & 1;

    SameLine(); AlignTextToFramePadding();

    PushFont(iris->ui.font_code);

    if (core_adma) Text("ADMA"); else TextDisabled("ADMA"); SameLine();
    if (core_fx) Text("Reverb"); else TextDisabled("Reverb"); SameLine();

    SeparatorEx(ImGuiSeparatorFlags_Vertical);
    SameLine();

    if (core_irq) Text("IRQ"); else TextDisabled("IRQ"); SameLine();
    if (core_irq_pending) Text("Pending"); else TextDisabled("Pending"); SameLine();

    SeparatorEx(ImGuiSeparatorFlags_Vertical);
    SameLine();

    // if (is_adma) {
    //     SameLine(); AlignTextToFramePadding();
    //     imgui::badge("ADMA", imgui::BADGE_SKY);
    // }

    // if (is_fx) {
    //     SameLine(); AlignTextToFramePadding();
    //     imgui::badge("Reverb", imgui::BADGE_PINK);
    // }

    // if (is_irq) {
    //     SameLine(); AlignTextToFramePadding();
    //     imgui::badge(is_irq_pending ? "IRQ pending" : "IRQ armed", is_irq_pending ? imgui::BADGE_RED : imgui::BADGE_AMBER);
    // }

    char buf[32];

    snprintf(buf, sizeof(buf), "%d/24 voices", active);

    SameLine();
    
    if (active) Text("%s", buf); else TextDisabled("%s", buf);
    PopFont();

    const bool is_any_mute = (get_mute_mask(iris, 0) | get_mute_mask(iris, 1)) != 0;

    if (is_any_mute) {
        float width = CalcTextSize(ICON_MS_VOLUME_UP " Unmute all").x + GetStyle().FramePadding.x * 2.0f;

        SameLine(std::max(GetCursorPosX(), GetContentRegionMax().x - width));

        if (Button(ICON_MS_VOLUME_UP " Unmute all"))
            clear_mutes(iris);
    }
}

static void show_core_tab(Instance* iris, spu2::Spu2* spu2, int c) {
    show_core_toolbar(iris, spu2, c);

    switch (core_page[c]) {
        case 0: show_voices_page(iris, spu2, c); break;
        case 1: show_registers_page(iris, spu2, c); break;
        case 2: show_reverb_page(iris, spu2, c); break;
    }
}

static void show_spdif_tab(Instance* iris, spu2::Spu2* spu2) {
    using namespace ImGui;

    imgui::section(iris, "S/PDIF");

    if (!begin_fields("##spdif"))
        return;

    const bool is_bitstream = spu2::adma_is_bitstream(spu2);
    const bool is_hifi = spu2::adma_is_hifi(spu2);

    field(iris, "OUT", "%04x", spu2->spdif_out);
    SameLine();
    tokens_begin(iris);
    token("BYPASS", (spu2->spdif_out >> 8) & 1, imgui::BADGE_SKY); SameLine();
    token("HIFI", (spu2->spdif_out >> 2) & 1, imgui::BADGE_VIOLET);
    tokens_end();

    field(iris, "MODE", "%04x", spu2->spdif_mode);
    field(iris, "MEDIA", "%04x", spu2->spdif_media);
    field(iris, "COPY", "%04x", spu2->spdif_copy);

    field(iris, "IRQINFO", "%04x", spu2->spdif_irq);
    SameLine();
    tokens_begin(iris);
    token("CORE0", (spu2->spdif_irq >> 2) & 1, imgui::BADGE_RED); SameLine();
    token("CORE1", (spu2->spdif_irq >> 3) & 1, imgui::BADGE_RED);
    tokens_end();

    field_label("ADMA format");
    Text("%s", is_hifi ? "HiFi PCM" : (is_bitstream ? "Bitstream (CORE0 bypass)" : "PCM"));

    EndTable();
}

bool Spu2Debugger::begin() {
    ImGui::SetNextWindowSizeConstraints(ImVec2(900, 560), ImVec2(FLT_MAX, FLT_MAX));

    return Applet::begin();
}

void Spu2Debugger::on_render() {
    using namespace ImGui;

    spu2::Spu2* spu2 = iris->ps2->spu2;

    spu2->voice_mute[0].store(get_mute_mask(iris, 0), std::memory_order_relaxed);
    spu2->voice_mute[1].store(get_mute_mask(iris, 1), std::memory_order_relaxed);

    if (BeginTabBar("##spu2tabbar")) {
        if (imgui::BeginTabItem("CORE0")) {
            show_core_tab(iris, spu2, 0);

            EndTabItem();
        }

        if (imgui::BeginTabItem("CORE1")) {
            show_core_tab(iris, spu2, 1);

            EndTabItem();
        }

        if (imgui::BeginTabItem("S/PDIF")) {
            show_spdif_tab(iris, spu2);

            EndTabItem();
        }

        EndTabBar();
    }
}

}

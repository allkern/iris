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
#include <cstdio>
#include <cstring>
#include <iterator>

#include "iris.hpp"

#include "res/IconsMaterialSymbols.h"
#include "ps2.hpp"
#include "widgets.hpp"

namespace iris {

using namespace widgets;

static constexpr int EE_TIMER_COUNT = 4;
static constexpr int IOP_TIMER_COUNT = 6;
static constexpr int HISTORY_SIZE = 120;
static constexpr int MAX_FLAGS = 7;

enum TimerState {
    TIMER_UNUSED,
    TIMER_STOPPED,
    TIMER_GATED,
    TIMER_COUNTING
};

struct TimerFlag {
    const char* name = "";
    const char* tooltip = "";
    bool set = false;
    ImVec4 color = {};
};

struct TimerInfo {
    int id = 0;
    int state = TIMER_UNUSED;

    uint32_t mode = 0;
    uint32_t counter = 0;
    uint32_t compare = 0;
    uint64_t range = 0x10000;
    int digits = 4;
    const char* clock = "";
    double rate = 0.0;
    uint64_t irq_counts = 0;
    bool irq_on_compare = false;
    uint64_t irqs = 0;
    bool intc_pending = false;
    bool intc_enabled = false;

    TimerFlag flags[MAX_FLAGS];
};

struct IrqHistory {
    float per_frame[HISTORY_SIZE] = {};
    uint64_t irqs[HISTORY_SIZE] = {};
    int64_t cycles[HISTORY_SIZE] = {};
    int count = 0;
};

static IrqHistory ee_history[EE_TIMER_COUNT];
static IrqHistory iop_history[IOP_TIMER_COUNT];
static int ee_selected = 0;
static int iop_selected = 0;

static const char* state_names[] = {
    "Unused",
    "Stopped",
    "Gated",
    "Counting"
};

static ImVec4 get_state_color(int state) {
    switch (state) {
        case TIMER_GATED: return imgui::BADGE_AMBER;
        case TIMER_COUNTING: return imgui::BADGE_GREEN;
    }

    return ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled);
}

static void format_time(char* buf, size_t size, double seconds) {
    if (seconds < 1e-6) {
        snprintf(buf, size, "%.1f ns", seconds * 1e9);
    } else if (seconds < 1e-3) {
        snprintf(buf, size, "%.2f us", seconds * 1e6);
    } else if (seconds < 1.0) {
        snprintf(buf, size, "%.2f ms", seconds * 1e3);
    } else {
        snprintf(buf, size, "%.2f s", seconds);
    }
}

static void format_rate(char* buf, size_t size, double hz) {
    if (hz < 1e3) {
        snprintf(buf, size, "%.1f Hz", hz);
    } else if (hz < 1e6) {
        snprintf(buf, size, "%.3f kHz", hz / 1e3);
    } else {
        snprintf(buf, size, "%.3f MHz", hz / 1e6);
    }
}

static double get_scheduler_rate(Instance* iris) {
    return (double)iris->ps2->gs->ee_clock * std::max(1, (int)iris->ps2->timescale);
}

static double get_hblank_rate(Instance* iris) {
    return (double)iris->ps2->gs->ee_clock / (std::max(1, iris->ps2->gs->scanline_cycles) * 2.0);
}

static TimerInfo get_ee_timer(Instance* iris, int i) {
    static const char* clocks[] = { "BUSCLK", "BUSCLK/16", "BUSCLK/256", "HBLANK" };

    const ee::timers::Timer* t = &iris->ps2->ee_timers->timer[i];
    const ee::intc::Intc* intc = iris->ps2->ee_intc;

    double busclk = iris->ps2->gs->ee_clock / 2.0;
    double rates[] = { busclk, busclk / 16.0, busclk / 256.0, get_hblank_rate(iris) };

    TimerInfo info;

    info.id = i;
    info.mode = t->mode;
    info.counter = ee::timers::peek_counter(iris->ps2->ee_timers, i);
    info.compare = t->compare & 0xffff;
    info.clock = clocks[t->clks];
    info.rate = rates[t->clks];
    info.irqs = t->irqs;
    info.intc_pending = (intc->stat >> (ee::intc::TIMER0 + i)) & 1;
    info.intc_enabled = (intc->mask >> (ee::intc::TIMER0 + i)) & 1;

    if (t->cue) {
        info.state = t->paused ? TIMER_GATED : TIMER_COUNTING;
    } else {
        info.state = t->mode ? TIMER_STOPPED : TIMER_UNUSED;
    }

    if (info.state == TIMER_COUNTING) {
        const bool is_past_compare = info.counter >= info.compare;

        uint64_t to_overflow = info.range - info.counter;
        uint64_t to_compare = is_past_compare ? to_overflow + info.compare : info.compare - info.counter;
        const bool can_overflow = !t->zret || is_past_compare;

        if (t->cmpe) {
            info.irq_counts = to_compare;
            info.irq_on_compare = true;
        }

        const bool is_overflow_next = t->ovfe && can_overflow && (!info.irq_counts || to_overflow < info.irq_counts);

        if (is_overflow_next) {
            info.irq_counts = to_overflow;
            info.irq_on_compare = false;
        }
    }

    info.flags[0] = { "GATE", "Gate enable", t->gate != 0, imgui::BADGE_AMBER };
    info.flags[1] = { "ZRET", "Zero return", t->zret != 0, imgui::BADGE_SKY };
    info.flags[2] = { "CMPE", "Compare IRQ enable", t->cmpe != 0, imgui::BADGE_BLUE };
    info.flags[3] = { "OVFE", "Overflow IRQ enable", t->ovfe != 0, imgui::BADGE_VIOLET };
    info.flags[4] = { "EQUF", "Compare flag", ((t->mode >> 10) & 1) != 0, imgui::BADGE_RED };
    info.flags[5] = { "OVFF", "Overflow flag", ((t->mode >> 11) & 1) != 0, imgui::BADGE_RED };

    return info;
}

static const char* get_iop_clock(const iop::timers::Timer* t, int i) {
    static const char* prescaled[] = { "SYSCLK", "SYSCLK/8", "SYSCLK/16", "SYSCLK/256" };

    const bool is_hblank = (i == 1 || i == 3) && t->use_ext;

    if (is_hblank)
        return "HBLANK";

    if (i >= 4)
        return prescaled[t->t4_prescaler | (t->t5_prescaler << 1)];

    if (i == 2 && t->t2_prescaler)
        return prescaled[1];

    return prescaled[0];
}

static TimerInfo get_iop_timer(Instance* iris, int i) {
    static const uint32_t sources[] = {
        iop::intc::TIMER0, iop::intc::TIMER1, iop::intc::TIMER2,
        iop::intc::TIMER3, iop::intc::TIMER4, iop::intc::TIMER5
    };

    const iop::timers::Timer* t = &iris->ps2->iop_timers->timer[i];
    const iop::intc::Intc* intc = iris->ps2->iop_intc;

    TimerInfo info;

    info.id = i;
    // The compare/overflow flags get set even if the timer was never set up
    info.state = (t->mode & ~0x1800) ? TIMER_COUNTING : TIMER_UNUSED;
    info.mode = t->mode;
    info.counter = iop::timers::peek_counter(iris->ps2->iop_timers, i);
    info.compare = t->target;
    info.range = i < 3 ? 0x10000ull : 0x100000000ull;
    info.digits = i < 3 ? 4 : 8;
    info.clock = get_iop_clock(t, i);
    info.irqs = t->irqs;
    info.intc_pending = (intc->stat & sources[i]) != 0;
    info.intc_enabled = (intc->mask & sources[i]) != 0;

    info.rate = (iris->ps2->gs->ee_clock / 16.0) * t->step / std::max(1u, t->delta_reload);

    // Counts left until the next compare/overflow event
    auto get_next_event = [&](uint64_t counter, bool* on_compare) -> uint64_t {
        const bool is_past_compare = counter >= info.compare;
        const bool can_overflow = !t->irq_reset || is_past_compare || info.compare == info.range - 1;

        uint64_t to_overflow = info.range - counter;
        uint64_t to_compare = is_past_compare ? to_overflow + info.compare : info.compare - counter;
        uint64_t next = 0;

        if (t->cmp_irq && info.compare) {
            next = to_compare;
            *on_compare = true;
        }

        if (t->ovf_irq && can_overflow && (!next || to_overflow < next)) {
            next = to_overflow;
            *on_compare = false;
        }

        return next;
    };

    const bool is_toggle = t->rep_irq && t->levl;

    if (info.state == TIMER_COUNTING && (t->irq_en || is_toggle))
        info.irq_counts = get_next_event(info.counter, &info.irq_on_compare);

    // In toggle mode the next event just sets INTF again if it's clear, the
    // one after that raises the IRQ
    if (info.irq_counts && !t->irq_en) {
        const bool is_reset = !info.irq_on_compare || t->irq_reset;

        info.irq_counts += get_next_event(is_reset ? 0 : info.compare, &info.irq_on_compare);
    }

    info.flags[0] = { "GATE", "Gate enable (not emulated)", t->gate_en != 0, imgui::BADGE_AMBER };
    info.flags[1] = { "RST", "Clear the counter on compare", t->irq_reset != 0, imgui::BADGE_SKY };
    info.flags[2] = { "CMP", "Compare IRQ enable", t->cmp_irq != 0, imgui::BADGE_BLUE };
    info.flags[3] = { "OVF", "Overflow IRQ enable", t->ovf_irq != 0, imgui::BADGE_VIOLET };
    info.flags[4] = { "REP", "Repeat IRQ", t->rep_irq != 0, imgui::BADGE_PINK };
    info.flags[5] = { "CMPF", "Compare flag", t->cmp_irq_set != 0, imgui::BADGE_RED };
    info.flags[6] = { "OVFF", "Overflow flag", t->ovf_irq_set != 0, imgui::BADGE_RED };

    return info;
}

static void update_history(IrqHistory* h, uint64_t irqs, int64_t cycles, int64_t max_gap) {
    if (h->count) {
        int64_t elapsed = cycles - h->cycles[HISTORY_SIZE - 1];

        if (!elapsed)
            return;

        // Start over on resets, or if we haven't been sampling for a while
        const bool is_stale = elapsed < 0 || elapsed > max_gap || irqs < h->irqs[HISTORY_SIZE - 1];

        if (is_stale) {
            *h = IrqHistory();
        }
    }

    uint64_t previous = h->count ? h->irqs[HISTORY_SIZE - 1] : irqs;

    std::memmove(h->per_frame, h->per_frame + 1, sizeof(h->per_frame) - sizeof(h->per_frame[0]));
    std::memmove(h->irqs, h->irqs + 1, sizeof(h->irqs) - sizeof(h->irqs[0]));
    std::memmove(h->cycles, h->cycles + 1, sizeof(h->cycles) - sizeof(h->cycles[0]));

    h->per_frame[HISTORY_SIZE - 1] = (float)(irqs - previous);
    h->irqs[HISTORY_SIZE - 1] = irqs;
    h->cycles[HISTORY_SIZE - 1] = cycles;

    h->count = std::min(h->count + 1, HISTORY_SIZE);
}

static double get_irq_rate(const IrqHistory* h, double scheduler_rate) {
    if (h->count < 2)
        return 0.0;

    int first = HISTORY_SIZE - h->count;
    int last = HISTORY_SIZE - 1;

    return (h->irqs[last] - h->irqs[first]) * scheduler_rate / (double)(h->cycles[last] - h->cycles[first]);
}

static void show_timer_table(Instance* iris, const char* id, const TimerInfo* timers, int count, int* selected) {
    using namespace ImGui;

    static const char* headers[] = {
        "Timer", "State", "Counter", "Compare", "Clock",
        "Rate", "Next IRQ", "IRQs", "INTC", "Flags"
    };

    static const char* tooltips[] = {
        nullptr,
        nullptr,
        "Current value",
        "Compare value",
        "Clock source",
        "Counts per second",
        "Emulated time left until IRQ",
        "IRQs raised since reset",
        "INTC state for this timer",
        nullptr
    };

    static const char* samples[] = {
        "Timer 0", "Counting", "", "00000000", "BUSCLK/256", "000.000 MHz", "000.00 ms", "0000000", "EN PEND", ""
    };

    static constexpr float BAR_WIDTH = 110.0f;

    ImGuiTableFlags flags =
        ImGuiTableFlags_RowBg |
        ImGuiTableFlags_BordersInnerV |
        ImGuiTableFlags_Resizable |
        ImGuiTableFlags_SizingFixedFit |
        ImGuiTableFlags_NoSavedSettings;

    if (!BeginTable(id, IM_ARRAYSIZE(headers), flags))
        return;

    PushFont(iris->ui.font_code);

    for (int i = 0; i < IM_ARRAYSIZE(headers); i++) {
        const bool is_last = i == IM_ARRAYSIZE(headers) - 1;

        float width = samples[i][0] ? CalcTextSize(samples[i]).x : BAR_WIDTH;

        if (is_last) {
            TableSetupColumn(headers[i], ImGuiTableColumnFlags_WidthStretch);
        } else {
            TableSetupColumn(headers[i], ImGuiTableColumnFlags_WidthFixed, width);
        }
    }

    PopFont();

    PushFont(iris->ui.font_small_code);

    TableNextRow(ImGuiTableRowFlags_Headers);

    for (int i = 0; i < IM_ARRAYSIZE(headers); i++) {
        TableSetColumnIndex(i);
        table_header(headers[i], tooltips[i]);
    }

    PopFont();

    char buf[64];

    for (int i = 0; i < count; i++) {
        const TimerInfo& t = timers[i];

        const bool is_active = t.state >= TIMER_GATED;

        ImVec4 color = get_state_color(t.state);

        PushID(i);

        TableNextRow();
        TableSetColumnIndex(0);

        PushFont(iris->ui.font_code);

        if (!is_active) {
            PushStyleColor(ImGuiCol_Text, GetStyleColorVec4(ImGuiCol_TextDisabled));
        }

        snprintf(buf, sizeof(buf), "Timer %d", i);

        if (Selectable(buf, *selected == i, ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowOverlap)) {
            *selected = i;
        }

        TableSetColumnIndex(1);
        PushFont(iris->ui.font_body);
        TextColored(color, "%s", state_names[t.state]);
        PopFont();

        TableSetColumnIndex(2);
        PushFont(iris->ui.font_small_code);
        snprintf(buf, sizeof(buf), "%0*x", t.digits, t.counter);
        level_bar((float)((double)t.counter / t.range), BAR_WIDTH, buf, color, t.compare ? (float)((double)t.compare / t.range) : -1.0f);
        PopFont();

        TableSetColumnIndex(3);
        Text("%0*x", t.digits, t.compare);

        TableSetColumnIndex(4);
        Text("%s", t.clock);

        TableSetColumnIndex(5);
        format_rate(buf, sizeof(buf), t.rate);
        Text("%s", buf);

        TableSetColumnIndex(6);

        if (t.irq_counts) {
            format_time(buf, sizeof(buf), t.irq_counts / t.rate);
            Text("%s", buf);
        } else {
            TextDisabled("-");
        }

        TableSetColumnIndex(7);
        Text("%llu", (unsigned long long)t.irqs);

        TableSetColumnIndex(8);
        tokens_begin(iris);
        token("EN", t.intc_enabled, imgui::BADGE_GREEN); SameLine();
        token("PEND", t.intc_pending, imgui::BADGE_RED);
        tokens_end();

        TableSetColumnIndex(9);
        tokens_begin(iris);

        for (int k = 0; k < MAX_FLAGS && t.flags[k].name[0]; k++) {
            if (k) {
                SameLine();
            }

            token(t.flags[k].name, t.flags[k].set, t.flags[k].color);

            // if (IsItemHovered(ImGuiHoveredFlags_DelayShort))
            //     SetTooltip("%s", t.flags[k].tooltip);
        }

        tokens_end();

        if (!is_active) {
            PopStyleColor();
        }

        PopFont();
        PopID();
    }

    EndTable();
}

static void show_counter_fields(Instance* iris, const TimerInfo& t) {
    using namespace ImGui;

    char buf[64];

    imgui::section(iris, "Counter");

    if (!begin_fields("##counter"))
        return;

    field(iris, "Counter", "%0*x", t.digits, t.counter);
    field_note("%u, %.1f%%", t.counter, t.counter * 100.0 / t.range);

    field(iris, "Compare", "%0*x", t.digits, t.compare);
    field_note("%u", t.compare);

    field(iris, "Clock", "%s", t.clock);

    format_rate(buf, sizeof(buf), t.rate);
    field(iris, "Rate", "%s", buf);

    format_time(buf, sizeof(buf), 1.0 / t.rate);
    field_note("%s per count", buf);

    if (t.compare) {
        format_time(buf, sizeof(buf), t.compare / t.rate);
        field(iris, "0 to compare", "%s", buf);
    }

    format_time(buf, sizeof(buf), t.range / t.rate);
    field(iris, "0 to overflow", "%s", buf);

    EndTable();
}

static void show_ee_mode_fields(Instance* iris, int i) {
    using namespace ImGui;

    static const char* gate_modes[] = {
        "count while low",
        "reset on rising edge",
        "reset on falling edge",
        "reset on both edges"
    };

    const ee::timers::Timer* t = &iris->ps2->ee_timers->timer[i];

    imgui::section(iris, "Mode");

    if (!begin_fields("##mode"))
        return;

    field(iris, "MODE", "%04x", t->mode);

    field_label("Counting");
    Text("%s", t->cue ? "Enabled" : "Disabled");

    field_label("Gate");

    if (t->gated) {
        Text("%s, %s", t->gats ? "VBLANK" : "HBLANK", gate_modes[t->gatm]);
    } else if (t->gate) {
        TextDisabled("Ignored (HBLANK clock)");
    } else {
        TextDisabled("Off");
    }

    field_label("On compare");
    Text("%s%s", t->zret ? "Clear counter" : "Keep counting", t->cmpe ? ", interrupt" : "");

    field_label("On overflow");
    Text("Wrap%s", t->ovfe ? ", interrupt" : "");

    // Only T0 and T1 have a HOLD register
    if (i < 2) {
        field(iris, "HOLD", "%04x", t->hold);
    }

    EndTable();
}

static void show_iop_mode_fields(Instance* iris, int i) {
    using namespace ImGui;

    const iop::timers::Timer* t = &iris->ps2->iop_timers->timer[i];

    imgui::section(iris, "Mode");

    if (!begin_fields("##mode"))
        return;

    field(iris, "MODE", "%04x", t->mode);

    field_label("Gate");

    if (t->gate_en) {
        Text("Mode %d", t->gate_mode);
        field_note("not emulated");
    } else {
        TextDisabled("Off");
    }

    field_label("On compare");

    if (t->cmp_irq) {
        Text("%s", t->irq_reset ? "Interrupt, clear counter" : "Interrupt");
    } else {
        Text("%s", t->irq_reset ? "Clear counter" : "Keep counting");
    }

    field_label("On overflow");
    Text("Wrap%s", t->ovf_irq ? ", interrupt" : "");

    field_label("Interrupts");
    Text("%s%s", t->rep_irq ? "Repeat" : "One-shot", (t->rep_irq && t->levl) ? ", toggle" : "");

    field_label("IRQ enable");
    token(t->irq_en ? "set" : "clear", t->irq_en, imgui::BADGE_GREEN);

    if (i == 0 && t->use_ext) {
        field_label("Ext. clock");
        TextDisabled("Pixel clock, not emulated");
    }

    EndTable();
}

static void show_irq_fields(Instance* iris, const TimerInfo& t, const IrqHistory* history) {
    using namespace ImGui;

    char buf[64];

    imgui::section(iris, "Interrupts");

    if (begin_fields("##irq")) {
        field_label("INTC");
        tokens_begin(iris);
        token("ENABLED", t.intc_enabled, imgui::BADGE_GREEN); SameLine();
        token("PENDING", t.intc_pending, imgui::BADGE_RED);
        tokens_end();

        field_label("Next");

        if (t.irq_counts) {
            format_time(buf, sizeof(buf), t.irq_counts / t.rate);

            PushFont(iris->ui.font_code);
            Text("%s", buf);
            PopFont();

            field_note("on %s", t.irq_on_compare ? "compare" : "overflow");
        } else {
            TextDisabled("None");
        }

        field(iris, "Raised", "%llu", (unsigned long long)t.irqs);

        format_rate(buf, sizeof(buf), get_irq_rate(history, get_scheduler_rate(iris)));
        field(iris, "Measured", "%s", buf);

        EndTable();
    }

    float peak = *std::max_element(std::begin(history->per_frame), std::end(history->per_frame));

    snprintf(buf, sizeof(buf), "IRQs per frame (peak %.0f)", peak);

    float height = std::clamp(GetContentRegionAvail().y - GetStyle().ItemSpacing.y, 40.0f, 80.0f);

    PushStyleColor(ImGuiCol_PlotHistogram, imgui::BADGE_SKY);
    PlotHistogram("##irqplot", history->per_frame, HISTORY_SIZE, 0, buf, 0.0f, std::max(1.0f, peak * 1.25f), ImVec2(GetContentRegionAvail().x, height));
    PopStyleColor();
}

static void show_timer_details(Instance* iris, const TimerInfo& t, const IrqHistory* history, bool is_ee) {
    using namespace ImGui;

    PushFont(iris->ui.font_bold);
    Text("%s Timer %d", is_ee ? "EE" : "IOP", t.id);
    PopFont();

    SameLine();
    TextColored(get_state_color(t.state), "%s", state_names[t.state]);

    ImGuiTableFlags flags = ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_SizingStretchSame | ImGuiTableFlags_NoSavedSettings;

    if (!BeginTable("##timerdetails", 3, flags))
        return;

    TableNextRow();

    TableSetColumnIndex(0);
    show_counter_fields(iris, t);

    TableSetColumnIndex(1);

    if (is_ee) {
        show_ee_mode_fields(iris, t.id);
    } else {
        show_iop_mode_fields(iris, t.id);
    }

    TableSetColumnIndex(2);
    show_irq_fields(iris, t, history);

    EndTable();
}

static void show_timers_tab(Instance* iris, const TimerInfo* timers, const IrqHistory* history, int count, int* selected, bool is_ee) {
    using namespace ImGui;

    show_timer_table(iris, is_ee ? "##eetimers" : "##ioptimers", timers, count, selected);

    if (BeginChild("##timer_footer", ImVec2(0.0f, 0.0f), ImGuiChildFlags_Borders))
        show_timer_details(iris, timers[*selected], &history[*selected], is_ee);

    EndChild();
}

static void show_scheduler_tab(Instance* iris) {
    using namespace ImGui;

    const scheduler::Scheduler* sched = iris->ps2->sched;
    const gs::Gs* gs = iris->ps2->gs;

    double rate = get_scheduler_rate(iris);
    double field_cycles = std::max(1.0, (double)gs->frame_cycles + gs->vblank_cycles);

    char buf[64];

    imgui::section(iris, "State");

    if (begin_fields("##sched")) {
        field(iris, "Now", "%lld", (long long)sched->now);
        format_time(buf, sizeof(buf), sched->now / rate);
        field_note("%s", buf);

        format_rate(buf, sizeof(buf), gs->ee_clock);
        field(iris, "EE clock", "%s", buf);
        field_note("timescale %dx", (int)iris->ps2->timescale);

        format_rate(buf, sizeof(buf), get_hblank_rate(iris));
        field(iris, "HBLANK", "%s", buf);

        format_rate(buf, sizeof(buf), gs->ee_clock / field_cycles);
        field(iris, "VBLANK", "%s", buf);
        SameLine();
        tokens_begin(iris);
        token("IN VBLANK", iris->ps2->ee_timers->vblank != 0, imgui::BADGE_AMBER);
        tokens_end();

        EndTable();
    }

    snprintf(buf, sizeof(buf), "Pending events (%zu)", sched->events.size());

    imgui::section(iris, buf);

    ImGuiTableFlags flags =
        ImGuiTableFlags_RowBg |
        ImGuiTableFlags_ScrollY |
        ImGuiTableFlags_BordersInnerV |
        ImGuiTableFlags_Resizable |
        ImGuiTableFlags_SizingFixedFit |
        ImGuiTableFlags_NoSavedSettings;

    if (!BeginTable("##schedevents", 4, flags))
        return;

    TableSetupScrollFreeze(0, 1);
    TableSetupColumn("Event", ImGuiTableColumnFlags_WidthFixed, 220.0f);
    TableSetupColumn("Cycles", ImGuiTableColumnFlags_WidthFixed, 110.0f);
    TableSetupColumn("Time", ImGuiTableColumnFlags_WidthFixed, 110.0f);
    TableSetupColumn("Field %", ImGuiTableColumnFlags_WidthStretch);

    PushFont(iris->ui.font_small_code);
    TableHeadersRow();
    PopFont();

    for (auto it = sched->events.rbegin(); it != sched->events.rend(); ++it) {
        int64_t left = it->deadline - sched->now;

        const bool is_due = left <= 0;

        TableNextRow();

        TableSetColumnIndex(0);
        Text("%s", it->name ? it->name : "Unnamed");

        PushFont(iris->ui.font_code);

        TableSetColumnIndex(1);
        Text("%lld", (long long)left);

        TableSetColumnIndex(2);

        if (is_due) {
            TextColored(imgui::BADGE_AMBER, "Due");
        } else {
            format_time(buf, sizeof(buf), left / rate);
            Text("%s", buf);
        }

        TableSetColumnIndex(3);

        float level = (float)std::clamp(left / field_cycles, 0.0, 1.0);

        Text("%.02f%%", level * 100.0f);
        // level_bar(level, std::max(1.0f, GetContentRegionAvail().x), "", imgui::BADGE_SKY);

        PopFont();
    }

    EndTable();
}

bool Timers::begin() {
    ImGui::SetNextWindowSizeConstraints(ImVec2(960, 460), ImVec2(FLT_MAX, FLT_MAX));

    return Applet::begin();
}

void Timers::on_render() {
    using namespace ImGui;

    // Note: The emulation thread rounds towards zero to match
    //       the EE, printf honors that so we'd be truncating
    //       every value we display
    int rounding = std::fegetround();

    std::fesetround(FE_TONEAREST);

    TimerInfo ee_timers[EE_TIMER_COUNT];
    TimerInfo iop_timers[IOP_TIMER_COUNT];

    int64_t now = iris->ps2->sched->now;
    int64_t max_gap = (int64_t)(get_scheduler_rate(iris) / 4.0);

    for (int i = 0; i < EE_TIMER_COUNT; i++) {
        ee_timers[i] = get_ee_timer(iris, i);

        update_history(&ee_history[i], ee_timers[i].irqs, now, max_gap);
    }

    for (int i = 0; i < IOP_TIMER_COUNT; i++) {
        iop_timers[i] = get_iop_timer(iris, i);

        update_history(&iop_history[i], iop_timers[i].irqs, now, max_gap);
    }

    if (BeginTabBar("##timers_tab_bar")) {
        if (imgui::BeginTabItem("EE")) {
            show_timers_tab(iris, ee_timers, ee_history, EE_TIMER_COUNT, &ee_selected, true);

            EndTabItem();
        }

        if (imgui::BeginTabItem("IOP")) {
            show_timers_tab(iris, iop_timers, iop_history, IOP_TIMER_COUNT, &iop_selected, false);

            EndTabItem();
        }

        if (imgui::BeginTabItem("Scheduler")) {
            show_scheduler_tab(iris);

            EndTabItem();
        }

        EndTabBar();
    }

    std::fesetround(rounding);
}

}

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

#include "axi_intc.hpp"

#include <bit>

namespace iris::axi::intc {

static void update_irq(Intc* intc);

Intc* create(logger::Logger* logger, int num_inputs, uint32_t edge_mask, IrqHandler irq_handler, void* irq_udata) {
    Intc* intc = new Intc();

    intc->hw.irq_handler = irq_handler;
    intc->hw.irq_udata = irq_udata;

    const bool all_inputs = num_inputs >= 32;

    if (all_inputs) {
        intc->input_mask = 0xffffffff;
    } else {
        intc->input_mask = (1u << num_inputs) - 1;
    }

    intc->edge_mask = edge_mask & intc->input_mask;

    intc->logger = logger;
    intc->logger_id = logger::register_source(logger, "axi_intc");

    reset(intc);

    return intc;
}

void reset(Intc* intc) {
    intc->isr = 0;
    intc->ier = 0;
    intc->mer = 0;

    update_irq(intc);
}

void destroy(Intc* intc) {
    delete intc;
}

static bool hardware_enabled(Intc* intc) {
    return (intc->mer & INTC_MER_HIE) != 0;
}

static bool master_enabled(Intc* intc) {
    return (intc->mer & INTC_MER_ME) != 0;
}

static bool valid_line(Intc* intc, int line) {
    const bool in_range = (line >= 0) && (line < 32);

    if (!in_range) {
        return false;
    }

    return (intc->input_mask & (1u << line)) != 0;
}

static uint32_t pending(Intc* intc) {
    return intc->isr & intc->ier & intc->input_mask;
}

static void latch_levels(Intc* intc) {
    if (!hardware_enabled(intc)) {
        return;
    }

    const uint32_t level_inputs = ~intc->edge_mask & intc->input_mask;

    intc->isr |= intc->levels & level_inputs;
}

static void update_irq(Intc* intc) {
    const bool has_pending = pending(intc) != 0;
    const bool irq = master_enabled(intc) && has_pending;

    if (irq == intc->irq) {
        return;
    }

    intc->irq = irq;

    if (intc->hw.irq_handler) {
        intc->hw.irq_handler(intc->hw.irq_udata, irq);
    }
}

static uint32_t read_ivr(Intc* intc) {
    uint32_t bits = pending(intc);

    if (!bits) {
        return INTC_IVR_NONE;
    }

    return std::countr_zero(bits);
}

static void write_isr(Intc* intc, uint32_t data) {
    if (hardware_enabled(intc)) {
        return;
    }

    intc->isr |= data & intc->input_mask;
}

static void write_iar(Intc* intc, uint32_t data) {
    intc->isr &= ~data;

    latch_levels(intc);
}

static void write_mer(Intc* intc, uint32_t data) {
    const uint32_t sticky_hie = intc->mer & INTC_MER_HIE;
    const uint32_t writable = data & (INTC_MER_ME | INTC_MER_HIE);

    intc->mer = writable | sticky_hie;

    latch_levels(intc);
}

uint64_t read32(Intc* intc, uint32_t addr) {
    addr &= 0xfff;

    switch (addr) {
        case 0x0000: return intc->isr;
        case 0x0004: return pending(intc);
        case 0x0008: return intc->ier;
        case 0x0018: return read_ivr(intc);
        case 0x001c: return intc->mer;
    }

    return 0;
}

void write32(Intc* intc, uint32_t addr, uint64_t data) {
    addr &= 0xfff;

    switch (addr) {
        case 0x0000: write_isr(intc, data); break;
        case 0x0008: intc->ier = data & intc->input_mask; break;
        case 0x000c: write_iar(intc, data); break;
        case 0x0010: intc->ier |= data & intc->input_mask; break;
        case 0x0014: intc->ier &= ~data; break;
        case 0x001c: write_mer(intc, data); break;
        default: return;
    }

    update_irq(intc);
}

void pulse(Intc* intc, int line) {
    if (!valid_line(intc, line)) {
        return;
    }

    if (!hardware_enabled(intc)) {
        return;
    }

    intc->isr |= 1u << line;

    update_irq(intc);
}

void set_level(Intc* intc, int line, bool level) {
    if (!valid_line(intc, line)) {
        return;
    }

    const uint32_t bit = 1u << line;
    const bool was_high = (intc->levels & bit) != 0;
    const bool is_edge = (intc->edge_mask & bit) != 0;
    const bool rising = level && !was_high;

    if (level) {
        intc->levels |= bit;
    } else {
        intc->levels &= ~bit;
    }

    if (!hardware_enabled(intc)) {
        return;
    }

    const bool latches = is_edge ? rising : level;

    if (latches) {
        intc->isr |= bit;
    }

    update_irq(intc);
}

bool irq_asserted(Intc* intc) {
    return intc->irq;
}

}

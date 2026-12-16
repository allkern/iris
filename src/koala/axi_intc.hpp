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

#include "logger.hpp"

#include <cstddef>
#include <cstdint>

namespace iris::axi::intc {

static constexpr uint32_t INTC_MER_ME = 0x01;
static constexpr uint32_t INTC_MER_HIE = 0x02;

static constexpr uint32_t INTC_IVR_NONE = 0xffffffff;

typedef void (*IrqHandler)(void* udata, bool level);

struct Intc {
    struct {
        IrqHandler irq_handler;
        void* irq_udata;
    } hw;

    uint32_t input_mask;
    uint32_t edge_mask;

    uint32_t isr;
    uint32_t ier;
    uint32_t mer;
    uint32_t levels;
    bool irq;

    logger::Logger* logger = nullptr;
    size_t logger_id = 0;
};

Intc* create(logger::Logger* logger, int num_inputs, uint32_t edge_mask, IrqHandler irq_handler, void* irq_udata);
void reset(Intc* intc);
void destroy(Intc* intc);
uint64_t read32(Intc* intc, uint32_t addr);
void write32(Intc* intc, uint32_t addr, uint64_t data);
void pulse(Intc* intc, int line);
void set_level(Intc* intc, int line, bool level);
bool irq_asserted(Intc* intc);

}

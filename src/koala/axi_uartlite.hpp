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

#include "scheduler.hpp"
#include "logger.hpp"

#include "axi_intc.hpp"

#include <queue>

namespace iris::axi::uartlite {

static constexpr uint32_t UARTLITE_STAT_RXVALID = 0x01;
static constexpr uint32_t UARTLITE_STAT_RXFULL = 0x02;
static constexpr uint32_t UARTLITE_STAT_TXEMPTY = 0x04;
static constexpr uint32_t UARTLITE_STAT_TXFULL = 0x08;
static constexpr uint32_t UARTLITE_STAT_IE = 0x10;
static constexpr uint32_t UARTLITE_STAT_OVERRUN = 0x20;
static constexpr uint32_t UARTLITE_STAT_FRAME = 0x40;
static constexpr uint32_t UARTLITE_STAT_PARITY = 0x80;

static constexpr uint32_t UARTLITE_CTRL_RST_TX = 0x01;
static constexpr uint32_t UARTLITE_CTRL_RST_RX = 0x02;
static constexpr uint32_t UARTLITE_CTRL_IE = 0x10;

static constexpr int64_t UARTLITE_EE_CLOCK = 294912000;
static constexpr int64_t UARTLITE_BAUD_RATE = 115200;
static constexpr int64_t UARTLITE_BYTE_CYCLES = (UARTLITE_EE_CLOCK * 10) / UARTLITE_BAUD_RATE;

typedef void (*TxHandler)(void* udata, uint8_t data);

struct UARTlite {
    struct {
        scheduler::Scheduler* sched;
        intc::Intc* intc;
        int irq_line;
        TxHandler tx_handler;
        void* tx_udata;
    } hw;

    uint8_t tx[16];
    uint8_t rx[16];
    uint32_t tx_index, tx_count;
    uint32_t rx_index, rx_count;
    uint8_t status;
    uint8_t tx_shift;
    bool tx_busy;

    logger::Logger* logger = nullptr;
    size_t logger_id = 0;
};

UARTlite* create(logger::Logger* logger, scheduler::Scheduler* sched, intc::Intc* intc, int irq_line, TxHandler tx_handler, void* tx_udata);
void reset(UARTlite* uartlite);
void destroy(UARTlite* uartlite);
uint64_t read32(UARTlite* uartlite, uint32_t addr);
void write32(UARTlite* uartlite, uint32_t addr, uint64_t data);
void send(UARTlite* uartlite, uint8_t data);

}

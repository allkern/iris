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

#include <cstddef>
#include <cstdint>

namespace iris::axi::iic {

static constexpr uint32_t IIC_GIE_ENABLE = 0x80000000;

static constexpr uint32_t IIC_INT_ARB_LOST = 0x01;
static constexpr uint32_t IIC_INT_TX_ERROR = 0x02;
static constexpr uint32_t IIC_INT_TX_EMPTY = 0x04;
static constexpr uint32_t IIC_INT_RX_FULL = 0x08;
static constexpr uint32_t IIC_INT_BNB = 0x10;
static constexpr uint32_t IIC_INT_AAS = 0x20;
static constexpr uint32_t IIC_INT_NAAS = 0x40;
static constexpr uint32_t IIC_INT_TX_HALF = 0x80;

static constexpr uint32_t IIC_CR_EN = 0x01;
static constexpr uint32_t IIC_CR_TX_FIFO_RST = 0x02;
static constexpr uint32_t IIC_CR_MSMS = 0x04;
static constexpr uint32_t IIC_CR_TX = 0x08;
static constexpr uint32_t IIC_CR_TXAK = 0x10;
static constexpr uint32_t IIC_CR_RSTA = 0x20;
static constexpr uint32_t IIC_CR_GC_EN = 0x40;

static constexpr uint32_t IIC_SR_ABGC = 0x01;
static constexpr uint32_t IIC_SR_AAS = 0x02;
static constexpr uint32_t IIC_SR_BB = 0x04;
static constexpr uint32_t IIC_SR_SRW = 0x08;
static constexpr uint32_t IIC_SR_TX_FIFO_FULL = 0x10;
static constexpr uint32_t IIC_SR_RX_FIFO_FULL = 0x20;
static constexpr uint32_t IIC_SR_RX_FIFO_EMPTY = 0x40;
static constexpr uint32_t IIC_SR_TX_FIFO_EMPTY = 0x80;

static constexpr uint32_t IIC_TX_START = 0x100;
static constexpr uint32_t IIC_TX_STOP = 0x200;

static constexpr uint32_t IIC_SOFTR_KEY = 0xa;

static constexpr int64_t IIC_EE_CLOCK = 294912000;
static constexpr int64_t IIC_BUS_CLOCK = 100000;
static constexpr int64_t IIC_BYTE_CYCLES = (IIC_EE_CLOCK * 9) / IIC_BUS_CLOCK;

enum BusState {
    IIC_BUS_IDLE,
    IIC_BUS_WRITE,
    IIC_BUS_READ_COUNT,
    IIC_BUS_READ,
    IIC_BUS_HOLD
};

struct Slave {
    void* udata;
    bool (*start)(void* udata, bool read);
    bool (*write)(void* udata, uint8_t data);
    uint8_t (*read)(void* udata, bool ack);
    void (*stop)(void* udata);
};

struct Iic {
    struct {
        scheduler::Scheduler* sched;
        intc::Intc* intc;
        int irq_line;
    } hw;

    Slave slaves[128];

    uint16_t tx[16];
    uint8_t rx[16];
    uint32_t tx_index, tx_count;
    uint32_t rx_index, rx_count;

    uint32_t gie;
    uint32_t isr;
    uint32_t ier;
    uint32_t cr;
    uint32_t adr;
    uint32_t ten_adr;
    uint32_t rx_pirq;
    uint32_t gpo;
    uint32_t timing[8];

    int bus_state;
    int active;
    uint32_t read_remaining;
    bool stop_after_read;
    bool step_pending;
    bool irq;

    logger::Logger* logger = nullptr;
    size_t logger_id = 0;
};

Iic* create(logger::Logger* logger, scheduler::Scheduler* sched, intc::Intc* intc, int irq_line);
void reset(Iic* iic);
void destroy(Iic* iic);
void attach(Iic* iic, uint8_t address, const Slave& slave);
uint64_t read8(Iic* iic, uint32_t addr);
uint64_t read16(Iic* iic, uint32_t addr);
uint64_t read32(Iic* iic, uint32_t addr);
void write8(Iic* iic, uint32_t addr, uint64_t data);
void write16(Iic* iic, uint32_t addr, uint64_t data);
void write32(Iic* iic, uint32_t addr, uint64_t data);

}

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

#include "axi_iic.hpp"

#include <cstring>

namespace iris::axi::iic {

static void update(Iic* iic);

Iic* create(logger::Logger* logger, scheduler::Scheduler* sched, intc::Intc* intc, int irq_line) {
    Iic* iic = new Iic();

    iic->hw.sched = sched;
    iic->hw.intc = intc;
    iic->hw.irq_line = irq_line;

    iic->logger = logger;
    iic->logger_id = logger::register_source(logger, "axi_iic");

    reset(iic);

    return iic;
}

void destroy(Iic* iic) {
    delete iic;
}

void attach(Iic* iic, uint8_t address, const Slave& slave) {
    iic->slaves[address & 0x7f] = slave;
}

static bool tx_empty(Iic* iic) {
    return iic->tx_count == 0;
}

static bool tx_full(Iic* iic) {
    return iic->tx_count == 16;
}

static bool rx_empty(Iic* iic) {
    return iic->rx_count == 0;
}

static bool rx_full(Iic* iic) {
    return iic->rx_count == 16;
}

static void tx_push(Iic* iic, uint16_t data) {
    iic->tx[(iic->tx_index + iic->tx_count) & 15] = data;
    iic->tx_count++;
}

static uint16_t tx_pop(Iic* iic) {
    uint16_t data = iic->tx[iic->tx_index];

    iic->tx_index = (iic->tx_index + 1) & 15;
    iic->tx_count--;

    return data;
}

static void tx_reset(Iic* iic) {
    iic->tx_index = 0;
    iic->tx_count = 0;
}

static void rx_push(Iic* iic, uint8_t data) {
    iic->rx[(iic->rx_index + iic->rx_count) & 15] = data;
    iic->rx_count++;
}

static uint8_t rx_pop(Iic* iic) {
    uint8_t data = iic->rx[iic->rx_index];

    iic->rx_index = (iic->rx_index + 1) & 15;
    iic->rx_count--;

    return data;
}

static void rx_reset(Iic* iic) {
    iic->rx_index = 0;
    iic->rx_count = 0;
}

static void release_bus(Iic* iic) {
    const bool has_active = iic->active != -1;

    if (has_active) {
        Slave& slave = iic->slaves[iic->active];

        if (slave.stop) {
            slave.stop(slave.udata);
        }
    }

    iic->active = -1;
    iic->bus_state = IIC_BUS_IDLE;
    iic->read_remaining = 0;
    iic->stop_after_read = false;
}

static void soft_reset(Iic* iic) {
    release_bus(iic);

    memset(iic->tx, 0, sizeof(iic->tx));
    memset(iic->rx, 0, sizeof(iic->rx));
    memset(iic->timing, 0, sizeof(iic->timing));

    tx_reset(iic);
    rx_reset(iic);

    iic->gie = 0;
    iic->isr = 0;
    iic->ier = 0;
    iic->cr = 0;
    iic->adr = 0;
    iic->ten_adr = 0;
    iic->rx_pirq = 0;
    iic->gpo = 0;

    update(iic);
}

void reset(Iic* iic) {
    iic->active = -1;
    iic->step_pending = false;

    soft_reset(iic);
}

static bool has_work(Iic* iic) {
    const bool enabled = (iic->cr & IIC_CR_EN) != 0;
    const bool reading = iic->bus_state == IIC_BUS_READ;
    const bool can_read = reading && !rx_full(iic);
    const bool can_transmit = !reading && !tx_empty(iic);

    return enabled && (can_read || can_transmit);
}

static void nack(Iic* iic) {
    iic->isr |= IIC_INT_TX_ERROR;

    tx_reset(iic);
    release_bus(iic);
}

static void start(Iic* iic, uint16_t entry) {
    const int address = (entry >> 1) & 0x7f;
    const bool read = (entry & 1) != 0;
    const bool stop = (entry & IIC_TX_STOP) != 0;

    const bool other_slave_active = (iic->active != -1) && (iic->active != address);

    if (other_slave_active) {
        release_bus(iic);
    }

    Slave& slave = iic->slaves[address];

    const bool present = slave.start != nullptr;
    const bool ack = present && slave.start(slave.udata, read);

    if (!ack) {
        iic->active = -1;

        nack(iic);

        return;
    }

    iic->active = address;

    if (read) {
        iic->bus_state = IIC_BUS_READ_COUNT;
    } else {
        iic->bus_state = IIC_BUS_WRITE;
    }

    if (stop) {
        release_bus(iic);
    }
}

static void write_byte(Iic* iic, uint16_t entry) {
    Slave& slave = iic->slaves[iic->active];

    const bool stop = (entry & IIC_TX_STOP) != 0;
    const bool ack = slave.write && slave.write(slave.udata, entry & 0xff);

    if (!ack) {
        nack(iic);

        return;
    }

    if (stop) {
        release_bus(iic);
    }
}

static void begin_read(Iic* iic, uint16_t entry) {
    const uint32_t count = entry & 0xff;
    const bool stop = (entry & IIC_TX_STOP) != 0;

    iic->read_remaining = count;
    iic->stop_after_read = stop;

    if (count) {
        iic->bus_state = IIC_BUS_READ;

        return;
    }

    if (stop) {
        release_bus(iic);
    } else {
        iic->bus_state = IIC_BUS_HOLD;
    }
}

static void read_byte(Iic* iic) {
    Slave& slave = iic->slaves[iic->active];

    const bool last = iic->read_remaining == 1;

    uint8_t data = 0xff;

    if (slave.read) {
        data = slave.read(slave.udata, !last);
    }

    rx_push(iic, data);

    iic->read_remaining--;

    if (!last) {
        return;
    }

    iic->isr |= IIC_INT_TX_ERROR;

    if (iic->stop_after_read) {
        release_bus(iic);
    } else {
        iic->bus_state = IIC_BUS_HOLD;
    }
}

static void step(Iic* iic) {
    if (!has_work(iic)) {
        return;
    }

    if (iic->bus_state == IIC_BUS_READ) {
        read_byte(iic);

        return;
    }

    uint16_t entry = tx_pop(iic);

    const bool is_start = (entry & IIC_TX_START) != 0;

    if (is_start) {
        start(iic, entry);

        return;
    }

    switch (iic->bus_state) {
        case IIC_BUS_WRITE: write_byte(iic, entry); return;
        case IIC_BUS_READ_COUNT: begin_read(iic, entry); return;
    }

    iris_debug(iic, "Dropping TX FIFO entry %03x outside of a transfer", entry);
}

static void kick(Iic* iic);

static void step_event(void* udata, int overshoot) {
    Iic* iic = (Iic*)udata;

    iic->step_pending = false;

    step(iic);
    update(iic);
    kick(iic);
}

static void kick(Iic* iic) {
    if (iic->step_pending) {
        return;
    }

    if (!has_work(iic)) {
        return;
    }

    scheduler::Event event;

    event.callback = step_event;
    event.udata = iic;
    event.cycles = IIC_BYTE_CYCLES;
    event.name = "axi_iic byte";

    scheduler::schedule(iic->hw.sched, event);

    iic->step_pending = true;
}

static void update_conditions(Iic* iic) {
    const bool tx_is_empty = tx_empty(iic);
    const bool tx_is_half_empty = iic->tx_count <= 8;
    const bool rx_reached_pirq = iic->rx_count > iic->rx_pirq;
    const bool bus_free = iic->bus_state == IIC_BUS_IDLE;

    if (tx_is_empty) {
        iic->isr |= IIC_INT_TX_EMPTY;
    }

    if (tx_is_half_empty) {
        iic->isr |= IIC_INT_TX_HALF;
    }

    if (rx_reached_pirq) {
        iic->isr |= IIC_INT_RX_FULL;
    }

    if (bus_free) {
        iic->isr |= IIC_INT_BNB;
    }
}

static void update_irq(Iic* iic) {
    const bool enabled = (iic->gie & IIC_GIE_ENABLE) != 0;
    const bool has_pending = (iic->isr & iic->ier & 0xff) != 0;
    const bool irq = enabled && has_pending;

    if (irq == iic->irq) {
        return;
    }

    iic->irq = irq;

    if (iic->hw.intc) {
        intc::set_level(iic->hw.intc, iic->hw.irq_line, irq);
    }
}

static void update(Iic* iic) {
    update_conditions(iic);
    update_irq(iic);
}

static uint32_t read_sr(Iic* iic) {
    const bool busy = iic->bus_state != IIC_BUS_IDLE;
    const bool reading = (iic->bus_state == IIC_BUS_READ) || (iic->bus_state == IIC_BUS_READ_COUNT);

    uint32_t sr = 0;

    if (busy) {
        sr |= IIC_SR_BB;
    }

    if (reading) {
        sr |= IIC_SR_SRW;
    }

    if (tx_full(iic)) {
        sr |= IIC_SR_TX_FIFO_FULL;
    }

    if (rx_full(iic)) {
        sr |= IIC_SR_RX_FIFO_FULL;
    }

    if (rx_empty(iic)) {
        sr |= IIC_SR_RX_FIFO_EMPTY;
    }

    if (tx_empty(iic)) {
        sr |= IIC_SR_TX_FIFO_EMPTY;
    }

    return sr;
}

static uint32_t occupancy(uint32_t count) {
    if (!count) {
        return 0;
    }

    return count - 1;
}

static uint8_t read_rx(Iic* iic) {
    if (rx_empty(iic)) {
        return 0;
    }

    uint8_t data = rx_pop(iic);

    update(iic);
    kick(iic);

    return data;
}

static void write_tx(Iic* iic, uint32_t data) {
    if (tx_full(iic)) {
        return;
    }

    tx_push(iic, data & 0x3ff);

    update(iic);
    kick(iic);
}

static void write_cr(Iic* iic, uint32_t data) {
    const bool msms_rising = (data & IIC_CR_MSMS) && !(iic->cr & IIC_CR_MSMS);

    iic->cr = data & 0x7f;

    if (data & IIC_CR_TX_FIFO_RST) {
        tx_reset(iic);
    }

    if (msms_rising) {
        iris_warning(iic, "Standard mode transfers are not implemented");
    }

    update(iic);
    kick(iic);
}

static void write_gie(Iic* iic, uint32_t data) {
    iic->gie = data & IIC_GIE_ENABLE;

    update(iic);
}

static void write_isr(Iic* iic, uint32_t data) {
    iic->isr ^= data & 0xff;

    update(iic);
}

static void write_ier(Iic* iic, uint32_t data) {
    iic->ier = data & 0xff;

    update(iic);
}

static void write_rx_pirq(Iic* iic, uint32_t data) {
    iic->rx_pirq = data & 0xf;

    update(iic);
}

static void write_softr(Iic* iic, uint32_t data) {
    const bool is_key = (data & 0xf) == IIC_SOFTR_KEY;

    if (!is_key) {
        return;
    }

    soft_reset(iic);
}

static bool is_timing_register(uint32_t addr) {
    return (addr >= 0x0128) && (addr <= 0x0144);
}

uint64_t read32(Iic* iic, uint32_t addr) {
    addr &= 0xfff;

    if (is_timing_register(addr)) {
        return iic->timing[(addr - 0x0128) >> 2];
    }

    switch (addr) {
        case 0x001c: return iic->gie;
        case 0x0020: return iic->isr;
        case 0x0028: return iic->ier;
        case 0x0100: return iic->cr;
        case 0x0104: return read_sr(iic);
        case 0x010c: return read_rx(iic);
        case 0x0110: return iic->adr;
        case 0x0114: return occupancy(iic->tx_count);
        case 0x0118: return occupancy(iic->rx_count);
        case 0x011c: return iic->ten_adr;
        case 0x0120: return iic->rx_pirq;
        case 0x0124: return iic->gpo;
    }

    return 0;
}

void write32(Iic* iic, uint32_t addr, uint64_t data) {
    addr &= 0xfff;

    if (is_timing_register(addr)) {
        iic->timing[(addr - 0x0128) >> 2] = data;

        return;
    }

    switch (addr) {
        case 0x001c: write_gie(iic, data); return;
        case 0x0020: write_isr(iic, data); return;
        case 0x0028: write_ier(iic, data); return;
        case 0x0040: write_softr(iic, data); return;
        case 0x0100: write_cr(iic, data); return;
        case 0x0108: write_tx(iic, data); return;
        case 0x0110: iic->adr = data & 0xff; return;
        case 0x011c: iic->ten_adr = data & 0x7; return;
        case 0x0120: write_rx_pirq(iic, data); return;
        case 0x0124: iic->gpo = data; return;
    }
}

uint64_t read8(Iic* iic, uint32_t addr) {
    const uint32_t shift = (addr & 3) * 8;

    return (read32(iic, addr & ~3u) >> shift) & 0xff;
}

uint64_t read16(Iic* iic, uint32_t addr) {
    const uint32_t shift = (addr & 2) * 8;

    return (read32(iic, addr & ~3u) >> shift) & 0xffff;
}

void write8(Iic* iic, uint32_t addr, uint64_t data) {
    const uint32_t shift = (addr & 3) * 8;

    write32(iic, addr & ~3u, (data & 0xff) << shift);
}

void write16(Iic* iic, uint32_t addr, uint64_t data) {
    const uint32_t shift = (addr & 2) * 8;

    write32(iic, addr & ~3u, (data & 0xffff) << shift);
}

}

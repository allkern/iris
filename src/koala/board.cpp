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

#include "board.hpp"

#include "ee/bus.hpp"
#include "ee/intc.hpp"
#include "iop/bus.hpp"
#include "iop/iop.hpp"
#include "iop/iop_def.hpp"

namespace iris::koala::board {

static void cascade_handler(void* udata, bool level) {
    Board* board = (Board*)udata;

    ee::intc::set_level(board->hw.ee_intc, EE_INTC_CASCADE, level);
}

static void ee_uartlite_tx(void* udata, uint8_t data) {
    Board* board = (Board*)udata;
    ee::bus::Bus* bus = board->hw.ee_bus;

    if (bus->kputchar) {
        bus->kputchar(bus->kputchar_udata, (char)data);
    }
}

static void sc_uartlite_tx(void* udata, uint8_t data) {
    Board* board = (Board*)udata;
    iop::Iop* iop = board->hw.iop;

    if (iop->kputchar) {
        iop->kputchar(iop->kputchar_udata, (char)data);
    }
}

static void map_ee_window(Board* board) {
    uint8_t* base = nullptr;

    if (board->hw.ee_ram) {
        const size_t offset = (size_t)board->ee_bank * IOP_EE_WINDOW_SIZE;
        const bool in_range = offset + IOP_EE_WINDOW_SIZE <= board->hw.ee_ram->size;

        if (in_range) {
            base = board->hw.ee_ram->buf + offset;
        }
    }

    iop::bus::map_ee_window(board->hw.iop_bus, base);
}

Board* create(logger::Logger* logger, scheduler::Scheduler* sched, ee::intc::Intc* ee_intc, ee::bus::Bus* ee_bus, iop::Iop* iop, iop::bus::Bus* iop_bus) {
    Board* board = new Board();

    board->hw.ee_intc = ee_intc;
    board->hw.ee_bus = ee_bus;
    board->hw.iop = iop;
    board->hw.iop_bus = iop_bus;
    board->hw.ee_ram = nullptr;

    board->logger = logger;
    board->logger_id = logger::register_source(logger, "koala");

    // input 0 - UARTlite (edge)
    // input 1 - IIC (level)
    board->intc = axi::intc::create(logger, AXI_INTC_INPUTS, AXI_INTC_EDGE_MASK, cascade_handler, board);
    board->ee_uartlite = axi::uartlite::create(logger, sched, board->intc, AXI_INTC_UARTLITE, ee_uartlite_tx, board);
    board->sc_uartlite = axi::uartlite::create(logger, sched, nullptr, 0, sc_uartlite_tx, board);
    board->iic = axi::iic::create(logger, sched, board->intc, AXI_INTC_IIC);

    reset(board);

    return board;
}

void set_ee_ram(Board* board, ram::Ram* ee_ram) {
    board->hw.ee_ram = ee_ram;

    map_ee_window(board);
}

void reset(Board* board) {
    axi::intc::reset(board->intc);
    axi::uartlite::reset(board->ee_uartlite);
    axi::uartlite::reset(board->sc_uartlite);
    axi::iic::reset(board->iic);

    board->ee_held = true;
    board->ee_start_pending = false;
    board->power_off_pending = false;
    board->reboot_pending = false;
    board->ee_entry = 0;
    board->ee_arg = 0;
    board->ee_bank = 0;

    map_ee_window(board);
}

void destroy(Board* board) {
    iop::bus::map_ee_window(board->hw.iop_bus, nullptr);
    ee::intc::set_level(board->hw.ee_intc, EE_INTC_CASCADE, false);

    axi::iic::destroy(board->iic);
    axi::uartlite::destroy(board->ee_uartlite);
    axi::uartlite::destroy(board->sc_uartlite);
    axi::intc::destroy(board->intc);

    delete board;
}

bool is_ee_held(Board* board) {
    return board->ee_held;
}

bool take_ee_start(Board* board) {
    if (!board->ee_start_pending) {
        return false;
    }

    board->ee_start_pending = false;

    return true;
}

bool take_power_off(Board* board) {
    if (!board->power_off_pending) {
        return false;
    }

    board->power_off_pending = false;

    return true;
}

bool take_reboot(Board* board) {
    if (!board->reboot_pending) {
        return false;
    }

    board->reboot_pending = false;

    return true;
}

static uint64_t narrow(uint64_t word, uint32_t addr, int bytes) {
    const uint32_t shift = (addr & (4 - bytes)) * 8;
    const uint64_t mask = (1ull << (bytes * 8)) - 1;

    return (word >> shift) & mask;
}

static uint64_t widen(uint64_t data, uint32_t addr, int bytes) {
    const uint32_t shift = (addr & (4 - bytes)) * 8;
    const uint64_t mask = (1ull << (bytes * 8)) - 1;

    return (data & mask) << shift;
}

static uint32_t ee_slot(uint32_t addr) {
    return addr & 0xfffff000;
}

static uint32_t read_ee_syscon(Board* board, uint32_t addr) {
    switch (addr & 0xfff) {
        case 0x000: return board->ee_entry;
        case 0x004: return board->ee_arg;
        case 0x008: return SYSCON_ID;
    }

    return 0;
}

uint64_t ee_read32(Board* board, uint32_t addr) {
    switch (ee_slot(addr)) {
        case EE_UARTLITE_BASE: return axi::uartlite::read32(board->ee_uartlite, addr);
        case EE_INTC_BASE: return axi::intc::read32(board->intc, addr);
        case EE_IIC_BASE: return axi::iic::read32(board->iic, addr);
        case EE_SYSCON_BASE: return read_ee_syscon(board, addr);
    }

    return 0;
}

uint64_t ee_read8(Board* board, uint32_t addr) {
    if (ee_slot(addr) == EE_IIC_BASE) {
        return axi::iic::read8(board->iic, addr);
    }

    return narrow(ee_read32(board, addr & ~3u), addr, 1);
}

uint64_t ee_read16(Board* board, uint32_t addr) {
    if (ee_slot(addr) == EE_IIC_BASE) {
        return axi::iic::read16(board->iic, addr);
    }

    return narrow(ee_read32(board, addr & ~3u), addr, 2);
}

void ee_write32(Board* board, uint32_t addr, uint64_t data) {
    switch (ee_slot(addr)) {
        case EE_UARTLITE_BASE: axi::uartlite::write32(board->ee_uartlite, addr, data); return;
        case EE_INTC_BASE: axi::intc::write32(board->intc, addr, data); return;
        case EE_IIC_BASE: axi::iic::write32(board->iic, addr, data); return;
    }
}

void ee_write8(Board* board, uint32_t addr, uint64_t data) {
    if (ee_slot(addr) == EE_IIC_BASE) {
        axi::iic::write8(board->iic, addr, data);

        return;
    }

    ee_write32(board, addr & ~3u, widen(data, addr, 1));
}

void ee_write16(Board* board, uint32_t addr, uint64_t data) {
    if (ee_slot(addr) == EE_IIC_BASE) {
        axi::iic::write16(board->iic, addr, data);

        return;
    }

    ee_write32(board, addr & ~3u, widen(data, addr, 2));
}

static bool is_iop_uartlite(uint32_t addr) {
    return (addr & 0xffffff00) == IOP_UARTLITE_BASE;
}

static bool is_iop_iic(uint32_t addr) {
    return (addr >= IOP_IIC_BASE) && (addr <= IOP_IIC_END);
}

static uint32_t iic_offset(uint32_t addr) {
    return addr - IOP_IIC_BASE;
}

static uint32_t read_iop_syscon(Board* board, uint32_t addr) {
    switch (addr & 0xff) {
        case 0x00: return board->ee_held ? SYSCON_EE_RESET_HOLD : 0;
        case 0x04: return board->ee_entry;
        case 0x08: return board->ee_arg;
        case 0x0c: return board->ee_bank;
        case 0x10: return SYSCON_ID;
    }

    return 0;
}

static void write_ee_reset(Board* board, uint32_t data) {
    const bool hold = (data & SYSCON_EE_RESET_HOLD) != 0;
    const bool releasing = board->ee_held && !hold;

    board->ee_held = hold;

    if (releasing) {
        board->ee_start_pending = true;
    }
}

static void write_power(Board* board, uint32_t data) {
    if (data & SYSCON_POWER_OFF) {
        board->power_off_pending = true;
    }

    if (data & SYSCON_POWER_REBOOT) {
        board->reboot_pending = true;
    }
}

static void write_ee_bank(Board* board, uint32_t data) {
    board->ee_bank = data & 3;

    map_ee_window(board);
}

static void write_iop_syscon(Board* board, uint32_t addr, uint32_t data) {
    switch (addr & 0xff) {
        case 0x00: write_ee_reset(board, data); return;
        case 0x04: board->ee_entry = data; return;
        case 0x08: board->ee_arg = data; return;
        case 0x0c: write_ee_bank(board, data); return;
        case 0x14: write_power(board, data); return;
    }
}

uint32_t iop_read32(Board* board, uint32_t addr) {
    if (is_iop_uartlite(addr)) {
        return axi::uartlite::read32(board->sc_uartlite, addr & 0xff);
    }

    if (is_iop_iic(addr)) {
        return axi::iic::read32(board->iic, iic_offset(addr));
    }

    return read_iop_syscon(board, addr);
}

uint32_t iop_read8(Board* board, uint32_t addr) {
    if (is_iop_iic(addr)) {
        return axi::iic::read8(board->iic, iic_offset(addr));
    }

    return narrow(iop_read32(board, addr & ~3u), addr, 1);
}

uint32_t iop_read16(Board* board, uint32_t addr) {
    if (is_iop_iic(addr)) {
        return axi::iic::read16(board->iic, iic_offset(addr));
    }

    return narrow(iop_read32(board, addr & ~3u), addr, 2);
}

void iop_write32(Board* board, uint32_t addr, uint32_t data) {
    if (is_iop_uartlite(addr)) {
        axi::uartlite::write32(board->sc_uartlite, addr & 0xff, data);

        return;
    }

    if (is_iop_iic(addr)) {
        axi::iic::write32(board->iic, iic_offset(addr), data);

        return;
    }

    write_iop_syscon(board, addr, data);
}

void iop_write8(Board* board, uint32_t addr, uint32_t data) {
    if (is_iop_iic(addr)) {
        axi::iic::write8(board->iic, iic_offset(addr), data);

        return;
    }

    iop_write32(board, addr & ~3u, widen(data, addr, 1));
}

void iop_write16(Board* board, uint32_t addr, uint32_t data) {
    if (is_iop_iic(addr)) {
        axi::iic::write16(board->iic, iic_offset(addr), data);

        return;
    }

    iop_write32(board, addr & ~3u, widen(data, addr, 2));
}

}

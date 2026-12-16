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

#include "axi_uartlite.hpp"

namespace iris::axi::uartlite {

UARTlite* create(logger::Logger* logger, scheduler::Scheduler* sched) {
    UARTlite* uartlite = new UARTlite();

    reset(uartlite);

    uartlite->hw.sched = sched;

    uartlite->logger = logger;
    uartlite->logger_id = logger::register_source(logger, "uartlite");

    return uartlite;
}

void reset(UARTlite* uartlite) {
    memset(uartlite->tx, 0, sizeof(uartlite->tx));
    memset(uartlite->rx, 0, sizeof(uartlite->rx));

    uartlite->tx_index = 0;
    uartlite->tx_count = 0;
    uartlite->rx_index = 0;
    uartlite->rx_count = 0;

    // TX FIFO empty, IRQs disabled
    uartlite->status = UARTLITE_STAT_TXEMPTY;
}

void destroy(UARTlite* uartlite) {
    delete uartlite;
}

static bool rx_empty(UARTlite* uartlite) { return uartlite->rx_count == 0; }
static bool rx_full(UARTlite* uartlite) { return uartlite->rx_count == 16; }
static bool tx_empty(UARTlite* uartlite) { return uartlite->tx_count == 0; }
static bool tx_full(UARTlite* uartlite) { return uartlite->tx_count == 16; }

static void rx_push(UARTlite* uartlite, uint8_t data) {
    uartlite->rx[(uartlite->rx_index + uartlite->rx_count) & 15] = data;
    uartlite->rx_count++;
}

static uint8_t rx_pop(UARTlite* uartlite) {
    uint8_t data = uartlite->rx[uartlite->rx_index];

    uartlite->rx_index = (uartlite->rx_index + 1) & 15;
    uartlite->rx_count--;

    return data;
}

static void rx_reset(UARTlite* uartlite) {
    uartlite->rx_index = 0;
    uartlite->rx_count = 0;
}

static void tx_push(UARTlite* uartlite, uint8_t data) {
    uartlite->tx[(uartlite->tx_index + uartlite->tx_count) & 15] = data;
    uartlite->tx_count++;
}

static uint8_t tx_pop(UARTlite* uartlite) {
    uint8_t data = uartlite->tx[uartlite->tx_index];

    uartlite->tx_index = (uartlite->tx_index + 1) & 15;
    uartlite->tx_count--;

    return data;
}

static void tx_reset(UARTlite* uartlite) {
    uartlite->tx_index = 0;
    uartlite->tx_count = 0;
}

static uint8_t read_rx(UARTlite* uartlite) {
    if (rx_empty(uartlite))
        return 0;

    return rx_pop(uartlite);
}

static uint8_t read_status(UARTlite* uartlite) {
    uartlite->status &= ~(UARTLITE_STAT_TXEMPTY | UARTLITE_STAT_TXFULL | UARTLITE_STAT_RXVALID | UARTLITE_STAT_RXFULL);

    if (tx_empty(uartlite)) uartlite->status |= UARTLITE_STAT_TXEMPTY;
    if (tx_full(uartlite)) uartlite->status |= UARTLITE_STAT_TXFULL;
    if (!rx_empty(uartlite)) uartlite->status |= UARTLITE_STAT_RXVALID;
    if (rx_full(uartlite)) uartlite->status |= UARTLITE_STAT_RXFULL;

    uint8_t status = uartlite->status;

    uartlite->status &= ~(UARTLITE_STAT_PARITY | UARTLITE_STAT_FRAME | UARTLITE_STAT_OVERRUN);

    return status;
}

static void write_tx(UARTlite* uartlite, uint8_t data) {
    if (tx_full(uartlite))
        return;

    tx_push(uartlite, data);
}

static void write_ctrl(UARTlite* uartlite, uint8_t data) {
    if (data & UARTLITE_CTRL_RST_RX) {
        rx_reset(uartlite);
    }

    if (data & UARTLITE_CTRL_RST_TX) {
        tx_reset(uartlite);
    }

    if (data & UARTLITE_CTRL_IE) {
        uartlite->status |= UARTLITE_STAT_IE;
    } else {
        uartlite->status &= ~UARTLITE_STAT_IE;
    }
}

uint64_t read32(UARTlite* uartlite, uint32_t addr) {
    addr &= 0xfff;

    switch (addr) {
        case 0x0000: return read_rx(uartlite);
        case 0x0008: return read_status(uartlite);
    }

    return 0;
}

void write32(UARTlite* uartlite, uint32_t addr, uint64_t data) {
    addr &= 0xfff;

    switch (addr) {
        case 0x0004: write_tx(uartlite, data); return;
        case 0x000c: write_ctrl(uartlite, data); return;
    }
}

void send(UARTlite* uartlite, uint8_t data) {
    if (rx_full(uartlite)) {
        uartlite->status |= UARTLITE_STAT_OVERRUN;

        return;
    }

    rx_push(uartlite, data);
}

uint8_t recv(UARTlite* uartlite) {
    if (tx_empty(uartlite))
        return 0;

    return tx_pop(uartlite);
}

}

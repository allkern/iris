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

/*
    Iris koala.station hardware emulation

    The koala.station is a fictional system I've been designing as a testbed for
    OS dev projects, it's based on the PS2 platform, but has some extra hardware
    and features meant for running OSes (and for me to practice OS dev concepts).

    The board has the following specs:
    - 288 MiB RDRAM for EE (32+4 MiB RAM/ECC x8 -> 256 MiB usable)
    - 64/128 MiB VRAM
    - 8 MiB EDORAM for Syscon/SBP (Security and Boot Processor)
    
    Extra hardware over PS2:
    - AXI UARTlite x2 (EE/SBP)
    - AXI INTC
    - AXI IIC (EEPROM+RTC)
    - EHCI controller (USB 2.0)
    - PCIe Root Complex

    In the koala.station board, the IOP has a very different role compared to the
    PS2, it takes on the role of a "Syscon" and SBP (Security and Boot Processor).

    At boot, the EE is disabled and all hardware is uninitialized, this includes
    the RDRAM controller (and thus RAM). The job of the SBP is to bring the system
    up, scan media for bootable operating systems and provide a graphical interface
    for the user to change boot settings and select an operating system.

    Once a system is selected, the SBP copies a bootloader/payload to EE RAM and
    kickstarts the EE. Once boot is complete, the SBP relinquishes access to the
    hardware and becomes a Syscon (short for SYStem CONtroller). It receives commands
    through the SBUS mailbox regs and executes them. The Syscon 1.0 firmware should
    implement a watchdog and provide commands to manage power states and retrieve
    information.

    Here's a rough summary of commands:
    00h SC_NO_OPERATION    No operation
    0Ah SC_POWER_S1        Transition to S1 power state
    0Bh SC_POWER_S2        Transition to S2 power state
    0Ch SC_POWER_S3        Transition to S3 power state
    0Dh SC_POWER_S4        Transition to S4 power state
    0Eh SC_POWER_S5        Transition to S5 power state
    0Fh SC_POWER_OFF       Power off the board
    10h SC_REBOOT          Full reset
    11h SC_EE_RESET        Warm reset back to boot selection
    20h SC_GET_EVENT       Power button and other events
    30h SC_SET_LED         Front-panel LEDs
    40h SC_WD_START        WD start
    41h SC_WD_KICK         WD kick
    42h SC_WD_STOP         WD stop
    43h SC_WD_SUSPEND      WD suspend
    50h SC_GET_INFO        Firmware version, board revision, RAM and VRAM sizes

    Memory map:
    0x15000000	EE	AXI UARTlite (EE)
    0x15001000	EE	AXI INTC (input 0 = UART, edge; input 1 = IIC, level)
    0x15002000	EE	AXI IIC
    0x15004000	EE	Boot/config registers
    0x1F805000	SC	Boot/config registers
    0x1F805100	SC	AXI UARTlite (SC)
    0x1F805200	SC	AXI IIC (same device as EE 0x15002000)
*/

#pragma once

#include <cstddef>
#include <cstdint>

#include "logger.hpp"
#include "scheduler.hpp"
#include "shared/ram.hpp"

#include "koala/axi_uartlite.hpp"
#include "koala/axi_intc.hpp"
#include "koala/axi_iic.hpp"

namespace iris::ee::intc { struct Intc; }
namespace iris::ee::bus { struct Bus; }
namespace iris::iop { struct Iop; }
namespace iris::iop::bus { struct Bus; }

namespace iris::koala::board {

inline constexpr uint32_t EE_MMIO_BASE = 0x15000000;
inline constexpr uint32_t EE_MMIO_END = 0x150fffff;
inline constexpr uint32_t EE_UARTLITE_BASE = 0x15000000;
inline constexpr uint32_t EE_INTC_BASE = 0x15001000;
inline constexpr uint32_t EE_IIC_BASE = 0x15002000;
inline constexpr uint32_t EE_SYSCON_BASE = 0x15004000;

inline constexpr uint32_t IOP_MMIO_BASE = 0x1f805000;
inline constexpr uint32_t IOP_MMIO_END = 0x1f8053ff;
inline constexpr uint32_t IOP_SYSCON_BASE = 0x1f805000;
inline constexpr uint32_t IOP_UARTLITE_BASE = 0x1f805100;
inline constexpr uint32_t IOP_IIC_BASE = 0x1f805200;
inline constexpr uint32_t IOP_IIC_END = 0x1f8053ff;

inline constexpr uint32_t IOP_EE_WINDOW_BASE = 0x18000000;
inline constexpr uint32_t IOP_EE_WINDOW_SIZE = 0x4000000;

inline constexpr uint32_t SYSCON_ID = 0x4c414f4b;
inline constexpr uint32_t SYSCON_EE_RESET_HOLD = 0x01;
inline constexpr uint32_t SYSCON_POWER_OFF = 0x01;
inline constexpr uint32_t SYSCON_POWER_REBOOT = 0x02;

inline constexpr int EE_INTC_CASCADE = 15;

inline constexpr int AXI_INTC_INPUTS = 32;
inline constexpr int AXI_INTC_UARTLITE = 0;
inline constexpr int AXI_INTC_IIC = 1;
inline constexpr uint32_t AXI_INTC_EDGE_MASK = ~(1u << AXI_INTC_IIC);

struct Board {
    struct {
        ee::intc::Intc* ee_intc;
        ee::bus::Bus* ee_bus;
        iop::Iop* iop;
        iop::bus::Bus* iop_bus;
        ram::Ram* ee_ram;
    } hw;

    axi::uartlite::UARTlite* ee_uartlite;
    axi::uartlite::UARTlite* sc_uartlite;
    axi::intc::Intc* intc;
    axi::iic::Iic* iic;

    bool ee_held;
    bool ee_start_pending;
    bool power_off_pending;
    bool reboot_pending;
    uint32_t ee_entry;
    uint32_t ee_arg;
    uint32_t ee_bank;

    logger::Logger* logger = nullptr;
    size_t logger_id = 0;
};

Board* create(logger::Logger* logger, scheduler::Scheduler* sched, ee::intc::Intc* ee_intc, ee::bus::Bus* ee_bus, iop::Iop* iop, iop::bus::Bus* iop_bus);
void set_ee_ram(Board* board, ram::Ram* ee_ram);
void reset(Board* board);
void destroy(Board* board);
bool is_ee_held(Board* board);
bool take_ee_start(Board* board);
bool take_power_off(Board* board);
bool take_reboot(Board* board);
uint64_t ee_read8(Board* board, uint32_t addr);
uint64_t ee_read16(Board* board, uint32_t addr);
uint64_t ee_read32(Board* board, uint32_t addr);
void ee_write8(Board* board, uint32_t addr, uint64_t data);
void ee_write16(Board* board, uint32_t addr, uint64_t data);
void ee_write32(Board* board, uint32_t addr, uint64_t data);
uint32_t iop_read8(Board* board, uint32_t addr);
uint32_t iop_read16(Board* board, uint32_t addr);
uint32_t iop_read32(Board* board, uint32_t addr);
void iop_write8(Board* board, uint32_t addr, uint32_t data);
void iop_write16(Board* board, uint32_t addr, uint32_t data);
void iop_write32(Board* board, uint32_t addr, uint32_t data);

}

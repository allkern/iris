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

#include "u128.h"
#include "bus.hpp"

#include "ee/intc.hpp"
#include "ee/dmac.hpp"
#include "scheduler.hpp"
#include "logger.hpp"

namespace iris::vu { struct Vu; }
namespace iris::ee::dmac { struct Dmac; }
namespace iris::ee::bus { struct Bus; }
namespace iris::mtvu { struct Mtvu; }

namespace iris::vif {

enum {
    VIF_IDLE,
    VIF_RECV_DATA
};

enum {
    VIF_ROLE_SERIAL,
    VIF_ROLE_FRONT,
    VIF_ROLE_WORKER
};

inline constexpr auto ERR_MII = 0x1;
inline constexpr auto STAT_VSS = 1 << 8;
inline constexpr auto STAT_VFS = 1 << 9;
inline constexpr auto STAT_VIS = 1 << 10;
inline constexpr auto STAT_FDR = 1 << 23;
inline constexpr auto VIF0_FIFO_BASE = 0x10004000;
inline constexpr auto VIF1_FIFO_BASE = 0x10005000;
inline constexpr auto STAT_INT = 1 << 11;
inline constexpr auto STAT_STALLS = 0x3f00;
inline constexpr auto FBRST_RST = 1 << 0;
inline constexpr auto FBRST_FBK = 1 << 1;
inline constexpr auto FBRST_STP = 1 << 2;
inline constexpr auto FBRST_STC = 1 << 3;

inline constexpr auto CMD_NOP = 0x00;
inline constexpr auto CMD_STCYCL = 0x01;
inline constexpr auto CMD_OFFSET = 0x02;
inline constexpr auto CMD_BASE = 0x03;
inline constexpr auto CMD_ITOP = 0x04;
inline constexpr auto CMD_STMOD = 0x05;
inline constexpr auto CMD_MSKPATH3 = 0x06;
inline constexpr auto CMD_MARK = 0x07;
inline constexpr auto CMD_FLUSHE = 0x10;
inline constexpr auto CMD_FLUSH = 0x11;
inline constexpr auto CMD_FLUSHA = 0x13;
inline constexpr auto CMD_MSCAL = 0x14;
inline constexpr auto CMD_MSCALF = 0x15;
inline constexpr auto CMD_MSCNT = 0x17;
inline constexpr auto CMD_STMASK = 0x20;
inline constexpr auto CMD_STROW = 0x30;
inline constexpr auto CMD_STCOL = 0x31;
inline constexpr auto CMD_MPG = 0x4A;
inline constexpr auto CMD_DIRECT = 0x50;
inline constexpr auto CMD_DIRECTHL = 0x51;
// 60h-7Fh UNPACK

inline constexpr auto UNPACK_S_32 = 0;
inline constexpr auto UNPACK_S_16 = 1;
inline constexpr auto UNPACK_S_8 = 2;
inline constexpr auto UNPACK_V2_32 = 4;
inline constexpr auto UNPACK_V2_16 = 5;
inline constexpr auto UNPACK_V2_8 = 6;
inline constexpr auto UNPACK_V3_32 = 8;
inline constexpr auto UNPACK_V3_16 = 9;
inline constexpr auto UNPACK_V3_8 = 10;
inline constexpr auto UNPACK_V4_32 = 12;
inline constexpr auto UNPACK_V4_16 = 13;
inline constexpr auto UNPACK_V4_8 = 14;
inline constexpr auto UNPACK_V4_5 = 15;

struct Vif {
    struct {
        vu::Vu* vu;
        scheduler::Scheduler* sched;
        ee::dmac::Dmac* dmac;
        gif::Gif* gif;
        ee::intc::Intc* intc;
        ee::bus::Bus* bus;
        mtvu::Mtvu* mtvu;
    } hw;

    uint32_t stat;
    int fdr = 0;
    uint32_t err;
    uint32_t mark;
    uint32_t cycle;
    uint32_t mode;
    uint32_t num;
    uint32_t mask;
    uint32_t code;
    uint32_t itops;
    uint32_t base;
    uint32_t ofst;
    uint32_t tops;
    uint32_t itop;
    uint32_t top;
    uint32_t r[4];
    uint32_t c[4];

    int dreq;
    int state;
    int pending_words;
    int shift;
    uint32_t cmd;
    uint128_t data;

    uint32_t addr;
    uint32_t unpack_num;
    uint32_t unpack_fmt;
    uint32_t unpack_usn;
    uint32_t unpack_cl;
    uint32_t unpack_wl;
    uint32_t unpack_skip;
    int unpack_wcount;
    uint32_t unpack_buf[16];
    uint32_t unpack_shift;
    uint32_t unpack_data;
    int unpack_mask;
    int unpack_cycle;
    int unpack_odd_start;
    uint32_t stream_words;

    int id;
    int role;

    logger::Logger* logger = nullptr;
    size_t logger_id = 0;
};

Vif* create(logger::Logger* logger, int id, scheduler::Scheduler* sched, ee::bus::Bus* bus);
void connect(Vif* vif, vu::Vu* vu, gif::Gif* gif, ee::intc::Intc* intc, ee::dmac::Dmac* dmac);
void reset(Vif* vif);
void destroy(Vif* vif);
uint64_t read32(Vif* vif, uint32_t addr);
void write32(Vif* vif, uint32_t addr, uint64_t data);
uint128_t read128(Vif* vif, uint32_t addr);
void write128(Vif* vif, uint32_t addr, uint128_t data);
uint32_t fifo_read(Vif* vif);
void fifo_write(Vif* vif, uint32_t data);

int get_dreq(Vif* vif);
void write_direct_qwords(Vif* vif, const uint8_t* data, uint32_t qwords);
void write_words(Vif* vif, const uint8_t* data, uint32_t count);
void write_fbrst(Vif* vif, uint32_t data);

inline uint32_t direct_qwords_pending(const Vif* vif) {
    if (vif->state != VIF_RECV_DATA || vif->shift || !vif->dreq) {
        return 0;
    }

    if (vif->cmd != CMD_DIRECT && vif->cmd != CMD_DIRECTHL) {
        return 0;
    }

    return (uint32_t)vif->pending_words / 4;
}

void unpack_words(Vif* vif, const uint8_t* data, uint32_t count);
uint32_t write_command_words(Vif* vif, const uint8_t* data, uint32_t count, bool allow_gif);
void upload_micro_qwords(Vif* vif, const uint8_t* data, uint32_t qwords);

inline uint32_t mpg_qwords_pending(const Vif* vif) {
    if (vif->state != VIF_RECV_DATA || vif->shift || !vif->dreq) {
        return 0;
    }

    if (vif->cmd != CMD_MPG) {
        return 0;
    }

    return (uint32_t)vif->pending_words / 4;
}

inline uint32_t unpack_words_pending(const Vif* vif) {
    if (vif->state != VIF_RECV_DATA || !vif->dreq) {
        return 0;
    }

    if ((vif->cmd & 0xe0) != 0x60) {
        return 0;
    }

    return (uint32_t)vif->pending_words;
}

}

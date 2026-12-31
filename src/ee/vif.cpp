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

#include <new>
#include <math.h>
#include <cstdlib>
#include <cstring>
#include <vector>
#include <array>

#ifdef _EE_USE_INTRINSICS
#include <immintrin.h>
#endif

#include "vif.hpp"
#include "gif.hpp"
#include "mtvu.hpp"

#include "profile_counters.hpp"

namespace iris::vif {

Vif* create(logger::Logger* logger, int id, scheduler::Scheduler* sched, ee::bus::Bus* bus) {
    Vif* vif = new Vif();

    vif->logger = logger;
    vif->logger_id = logger::register_source(logger, "vif");

    vif->hw.sched = sched;
    vif->hw.bus = bus;
    vif->id = id;

    reset(vif);

    return vif;
}

void connect(Vif* vif, vu::Vu* vu, gif::Gif* gif, ee::intc::Intc* intc, ee::dmac::Dmac* dmac) {
    vif->hw.vu = vu;
    vif->hw.gif = gif;
    vif->hw.intc = intc;
    vif->hw.dmac = dmac;
}

void reset(Vif* vif) {
    auto hw = vif->hw;
    int id = vif->id;
    int role = vif->role;

    logger::Logger* logger = vif->logger;
    size_t logger_id = vif->logger_id;

    new (vif) Vif();

    vif->logger = logger;
    vif->logger_id = logger_id;

    vif->hw = hw;
    vif->id = id;
    vif->role = role;

    vif->dreq = 1;
}

void destroy(Vif* vif) {
    delete vif;
}

static inline void vif_emit_vu_mem(Vif* vif, uint128_t data, int is_fill) {
    // Fastpath the most common case
    if (!vif->unpack_mask && !is_fill && vif->mode == 0) {
        *vu::get_vu_mem_ptr(vif->hw.vu, vif->addr++) = data;

        return;
    }

    if (vif->unpack_mask) {
        int cycle = (vif->unpack_cycle > 3) ? 3 : vif->unpack_cycle;
        int m[4], shift = (cycle & 3) * 8;
        uint32_t mask = (vif->mask >> shift) & 0xff;
        m[0] = (mask >> 0) & 3;
        m[1] = (mask >> 2) & 3;
        m[2] = (mask >> 4) & 3;
        m[3] = (mask >> 6) & 3;

        // Note: Mode 3 is undocumented, it sets the row registers
        //       to the value of the unpacked data, without changing
        //       the unpacked data itself.
        for (int i = 0; i < 4; i++) {
            if (m[i] == 0) {
                if (is_fill) {
                    data.u32[i] = vif->r[i];
                } else if (vif->mode == 0) {
                    continue;
                } else if (vif->mode == 1) {
                    // Addition decompression
                    data.u32[i] = vif->r[i] + data.u32[i];
                } else if (vif->mode == 2) {
                    // Subtraction decompression
                    data.u32[i] = vif->r[i] + data.u32[i];
                    vif->r[i] = data.u32[i];
                } else if (vif->mode == 3) {
                    vif->r[i] = data.u32[i];
                }
            } else if (m[i] == 1) {
                data.u32[i] = vif->r[i];
            } else if (m[i] == 2) {
                data.u32[i] = vif->c[cycle];
            } else {
                // m=3 masks this fields' write, so we fetch
                // the value from VU mem instead
                data.u32[i] = vu::get_vu_mem_ptr(vif->hw.vu, vif->addr)->u32[i];
            }
        }
    } else if (is_fill) {
        for (int i = 0; i < 4; i++)
            data.u32[i] = vif->r[i];
    } else {
        // Do mode processing only
        for (int i = 0; i < 4; i++) {
            if (vif->mode == 0) {
                continue;
            } else if (vif->mode == 1) {
                // Offset decompression
                data.u32[i] = vif->r[i] + data.u32[i];
            } else if (vif->mode == 2) {
                // Difference decompression
                data.u32[i] = vif->r[i] + data.u32[i];
                vif->r[i] = data.u32[i];
            } else if (vif->mode == 3) {
                vif->r[i] = data.u32[i];
            }
        }
    }

    *vu::get_vu_mem_ptr(vif->hw.vu, vif->addr++) = data;
}

static inline void vif_fill_rest_of_cycle(Vif* vif) {
    while (vif->unpack_cycle < (int)vif->unpack_wl && vif->unpack_wcount > 0) {
        vif_emit_vu_mem(vif, (uint128_t){ 0 }, 1);

        vif->unpack_cycle++;
        vif->unpack_wcount--;
    }
}

static inline void vif_write_vu_mem(Vif* vif, uint128_t data) {
    vif_emit_vu_mem(vif, data, 0);

    vif->unpack_cycle++;
    vif->unpack_wcount--;

    if (vif->unpack_cl >= vif->unpack_wl) {
        if (vif->unpack_cycle == (int)vif->unpack_wl) {
            vif->addr += vif->unpack_skip;
            vif->unpack_cycle = 0;
        }
    } else {
        if (vif->unpack_cycle == (int)vif->unpack_cl) {
            vif_fill_rest_of_cycle(vif);

            vif->unpack_cycle = 0;
        }
    }
}

static inline void vif_unpack_flush_fills(Vif* vif) {
    while (vif->unpack_wcount > 0) {
        vif_emit_vu_mem(vif, (uint128_t){ 0 }, 1);

        vif->unpack_cycle++;
        vif->unpack_wcount--;

        if (vif->unpack_cycle == (int)vif->unpack_wl) {
            vif->unpack_cycle = 0;
        }
    }

    vif->state = VIF_IDLE;
}

enum VifComponentSource : uint8_t {
    VIF_COMPONENT_DATA,
    VIF_COMPONENT_ROW,
    VIF_COMPONENT_COLUMN,
    VIF_COMPONENT_KEEP
};

struct VifVertexWriter {
    uint128_t* memory;
    uint32_t memory_mask;
    uint8_t sources[4][4];
};

static inline VifVertexWriter vif_begin_vertices(Vif* vif) {
    VifVertexWriter writer;

    writer.memory = vu::get_vu_mem_ptr(vif->hw.vu, 0);
    writer.memory_mask = vu::get_vu_mem_size(vif->hw.vu);

    for (int key = 0; key < 4; key++) {
        uint32_t mask = (vif->mask >> (key * 8)) & 0xff;

        for (int i = 0; i < 4; i++) {
            uint32_t source = VIF_COMPONENT_DATA;

            if (vif->unpack_mask) {
                source = (mask >> (i * 2)) & 3;
            }

            writer.sources[key][i] = (uint8_t)source;
        }
    }

    return writer;
}

static inline uint32_t vif_apply_mode(Vif* vif, int component, uint32_t value) {
    switch (vif->mode) {
        case 1: {
            return vif->r[component] + value;
        }

        case 2: {
            vif->r[component] = vif->r[component] + value;

            return vif->r[component];
        }

        case 3: {
            vif->r[component] = value;

            return value;
        }
    }

    return value;
}

static inline void vif_store_vertex(Vif* vif, const VifVertexWriter& writer, const uint128_t& data) {
    uint128_t& slot = writer.memory[vif->addr & writer.memory_mask];

    vif->addr++;

    if (!vif->unpack_mask && vif->mode == 0) {
        slot = data;

        return;
    }

    int key = 0;

    if (vif->unpack_mask) {
        key = vif->unpack_cycle > 3 ? 3 : vif->unpack_cycle;
    }

    const uint8_t* sources = writer.sources[key];

    uint128_t value = data;

    for (int i = 0; i < 4; i++) {
        switch (sources[i]) {
            case VIF_COMPONENT_DATA: {
                value.u32[i] = vif_apply_mode(vif, i, data.u32[i]);
            } break;

            case VIF_COMPONENT_ROW: {
                value.u32[i] = vif->r[i];
            } break;

            case VIF_COMPONENT_COLUMN: {
                value.u32[i] = vif->c[key];
            } break;

            case VIF_COMPONENT_KEEP: {
                value.u32[i] = slot.u32[i];
            } break;
        }
    }

    slot = value;
}

static inline void vif_write_data_vertex(Vif* vif, const VifVertexWriter& writer, const uint128_t& data) {
    vif_store_vertex(vif, writer, data);

    vif->unpack_cycle++;
    vif->unpack_wcount--;

    if (vif->unpack_cl >= vif->unpack_wl) {
        if (vif->unpack_cycle == (int)vif->unpack_wl) {
            vif->addr += vif->unpack_skip;
            vif->unpack_cycle = 0;
        }
    } else {
        if (vif->unpack_cycle == (int)vif->unpack_cl) {
            vif_fill_rest_of_cycle(vif);

            vif->unpack_cycle = 0;
        }
    }
}

void vif0_send_irq(void* udata, int overshoot) {
    Vif* vif = (Vif*)udata;

    ee::intc::irq(vif->hw.intc, ee::intc::VIF0);
}

void vif1_send_irq(void* udata, int overshoot) {
    Vif* vif = (Vif*)udata;

    ee::intc::irq(vif->hw.intc, ee::intc::VIF1);
}

static const char* vif_get_cmd_name(uint8_t cmd) {
    switch (cmd & 0x7f) {
        case CMD_NOP: return "NOP";
        case CMD_STCYCL: return "STCYCL";
        case CMD_OFFSET: return "OFFSET";
        case CMD_BASE: return "BASE";
        case CMD_ITOP: return "ITOP";
        case CMD_STMOD: return "STMOD";
        case CMD_MSKPATH3: return "MSKPATH3";
        case CMD_MARK: return "MARK";
        case CMD_FLUSHE: return "FLUSHE";
        case CMD_FLUSH: return "FLUSH";
        case CMD_FLUSHA: return "FLUSHA";
        case CMD_MSCAL: return "MSCAL";
        case CMD_MSCALF: return "MSCALF";
        case CMD_MSCNT: return "MSCNT";
        case CMD_STMASK: return "STMASK";
        case CMD_STROW: return "STROW";
        case CMD_STCOL: return "STCOL";
        case CMD_MPG: return "MPG";
        case CMD_DIRECT: return "DIRECT";
        case CMD_DIRECTHL: return "DIRECTHL";
    }

    if ((cmd & 0x60) == 0x60)
        return "UNPACK";

    return "?";
}

static inline bool vif_is_fifo(uint32_t addr) {
    uint32_t page = addr & 0xfffff000;

    return page == VIF0_FIFO_BASE || page == VIF1_FIFO_BASE;
}

static inline bool vif_command_carries_bulk_data(uint32_t cmd) {
    if (cmd == CMD_MPG || cmd == CMD_DIRECT || cmd == CMD_DIRECTHL) {
        return true;
    }

    return (cmd & 0xe0) == 0x60;
}

static inline void vif_front_skip_words(Vif* vif, uint32_t words) {
    vif->pending_words -= (int)words;

    if (!vif->pending_words) {
        vif->state = VIF_IDLE;
    }
}

static inline void vif_start_program(Vif* vif, uint32_t addr) {
    if (vif->role == VIF_ROLE_FRONT) {
        return;
    }

    vu::end_micro_upload(vif->hw.vu);
    vu::execute_program(vif->hw.vu, addr);
}

static inline void vif_continue_program(Vif* vif) {
    if (vif->role == VIF_ROLE_FRONT) {
        return;
    }

    vu::end_micro_upload(vif->hw.vu);
    vu::execute_program_tpc(vif->hw.vu);
}

static inline void vif_finish_empty_unpack(Vif* vif) {
    if (vif->role == VIF_ROLE_FRONT) {
        vif->state = VIF_IDLE;

        return;
    }

    vif_unpack_flush_fills(vif);
}

static inline void count_vif_word(Vif* vif) {
    if (vif->role == VIF_ROLE_FRONT) {
        return;
    }

    if (!vif->id) {
        profile::count(profile::VIF0_WORDS);

        return;
    }

    if (vif->state == VIF_IDLE) {
        profile::count(profile::VIF1_COMMAND_WORDS);

        return;
    }

    int command = vif->cmd & 0x7f;

    if (command == CMD_DIRECT || command == CMD_DIRECTHL) {
        profile::count(profile::VIF1_DIRECT_WORDS);
    } else if (command == CMD_MPG) {
        profile::count(profile::VIF1_MPG_WORDS);
    } else if ((command & 0x60) == 0x60) {
        profile::count(profile::VIF1_UNPACK_WORDS);
    } else {
        profile::count(profile::VIF1_REGISTER_WORDS);
    }
}

static inline void vif_handle_fifo_write(Vif* vif, uint32_t data) {
    count_vif_word(vif);

    vif->stream_words++;

    if (vif->state == VIF_IDLE) {
        vif->cmd = (data >> 24) & 0xff;
        vif->code = data;

        // iris_info(vif, "vif{}: Received command {:02x}, irq={} raw={:08x} ({})", vif->id, vif->cmd, (vif->cmd & 0x80) != 0, data, vif_get_cmd_name(vif->cmd));

        bool mark = (vif->cmd & 0x7f) == CMD_MARK;
        bool raises_irq = (vif->cmd & 0x80) && !(vif->err & ERR_MII);

        if (raises_irq && vif->role != VIF_ROLE_WORKER) {
            ee::intc::irq(vif->hw.intc, vif->id ? ee::intc::VIF1 : ee::intc::VIF0);

            // iris_debug(vif, "vif{}: Requested IRQ command={:02x}", vif->id, vif->cmd);

            vif->stat |= STAT_INT;

            // Note: MARK commands trigger the IRQ but don't stall the VIF.
            if (!mark) {
                vif->stat |= STAT_VIS;
                vif->dreq = 0;
            }
        }

        // iris_info(vif, "vif{}: {} code={:08x} num={:02x} imm={:04x}",
        //     vif->id, vif_get_cmd_name(vif->cmd), data, (data >> 16) & 0xff, data & 0xffff);

        switch ((data >> 24) & 0x7f) {
            case CMD_NOP: {
                // iris_debug(vif, "vif{}: NOP", vif->id);
            } break;
            case CMD_STCYCL: {
                // iris_debug(vif, "vif{}: STCYCL({:04x})", vif->id, data & 0xffff);

                vif->cycle = data & 0xffff;
            } break;
            case CMD_OFFSET: {
                // iris_debug(vif, "vif{}: OFFSET({:04x})", vif->id, data & 0xffff);

                // Set DBF to 0
                vif->stat &= ~0x80;

                // Set TOPS to BASE
                vif->tops = vif->base;

                vif->ofst = data & 0x3ff;
            } break;
            case CMD_BASE: {
                // iris_debug(vif, "vif{}: BASE({:04x})", vif->id, data & 0xffff);

                vif->base = data & 0x3ff;
            } break;
            case CMD_ITOP: {
                // iris_debug(vif, "vif{}: ITOP({:04x})", vif->id, data & 0xffff);

                vif->itops = data & 0x3ff;
            } break;
            case CMD_STMOD: {
                // iris_debug(vif, "vif{}: STMOD({:04x})", vif->id, data & 0xffff);

                vif->mode = data & 3;
            } break;
            case CMD_MSKPATH3: {
                // iris_debug(vif, "vif{}: MSKPATH3({:04x})", vif->id, data & 0xffff);

                gif::set_path3_mask(vif->hw.gif, (data & 0x8000) != 0);
            } break;
            case CMD_MARK: {
                // iris_debug(vif, "vif{}: MARK({:04x})", vif->id, data & 0xffff);

                vif->mark = data & 0xffff;
                vif->stat |= 0x40;
            } break;
            case CMD_FLUSHE: {
                // iris_debug(vif, "vif{}: FLUSHE", vif->id);
            } break;
            case CMD_FLUSH: {
                // Note: MASSIVE GRAN TURISMO HACK!
                //       GT3/4 expect IBT and stall bits to be set when a
                //       VIF IRQ occurs, CODE also needs to be set to the
                //       last command that caused a stall.
                //       This is admittedly a huge hack, but we can't really
                //       emulate any of this without properly implementing
                //       DMA timings.
                // iris_debug(vif, "vif{}: FLUSH", vif->id);
            } break;
            case CMD_FLUSHA: {
                // iris_debug(vif, "vif{}: FLUSHA", vif->id);
            } break;
            case CMD_MSCAL: {
                // iris_debug(vif, "vif{}: MSCAL({:04x})", vif->id, data & 0xffff);

                vif->top = vif->tops;

                // Toggle DBF
                vif->stat ^= 0x80;
                vif->tops = vif->base;
                vif->itop = vif->itops;

                if (vif->stat & 0x80) {
                    vif->tops += vif->ofst;
                }

                vif_start_program(vif, data & 0xffff);
            } break;
            case CMD_MSCALF: {
                // iris_debug(vif, "vif{}: MSCALF({:04x})", vif->id, data & 0xffff);

                vif->top = vif->tops;

                // Toggle DBF
                vif->stat ^= 0x80;
                vif->tops = vif->base;
                vif->itop = vif->itops;

                if (vif->stat & 0x80) {
                    vif->tops += vif->ofst;
                }

                vif_start_program(vif, data & 0xffff);
            } break;
            case CMD_MSCNT: {
                // iris_debug(vif, "vif{}: MSCNT({:08x})", vif->id, vu::get_tpc(vif->hw.vu));

                vif->top = vif->tops;

                // Toggle DBF
                vif->stat ^= 0x80;
                vif->tops = vif->base;
                vif->itop = vif->itops;

                if (vif->stat & 0x80) {
                    vif->tops += vif->ofst;
                }

                vif_continue_program(vif);
            } break;
            case CMD_STMASK: {
                // iris_debug(vif, "vif{}: STMASK({:04x})", vif->id, data & 0xffff);

                vif->state = VIF_RECV_DATA;
                vif->pending_words = 1;
            } break;
            case CMD_STROW: {
                // iris_debug(vif, "vif{}: STROW({:04x})", vif->id, data & 0xffff);

                vif->state = VIF_RECV_DATA;
                vif->pending_words = 4;
            } break;
            case CMD_STCOL: {
                // iris_debug(vif, "vif{}: STCOL({:04x})", vif->id, data & 0xffff);

                vif->state = VIF_RECV_DATA;
                vif->pending_words = 4;
            } break;
            case CMD_MPG: {
                // iris_debug(vif, "vif{}: MPG({:04x}, {:04x})", vif->id, (data >> 16) & 0xff, data & 0xffff);

                int num = (data >> 16) & 0xff;

                if (!num) num = 256;

                vif->addr = data & 0xffff;
                vif->state = VIF_RECV_DATA;
                vif->pending_words = num * 2;
                vif->shift = 0;

                if (vif->role != VIF_ROLE_FRONT) {
                    vu::begin_micro_upload(vif->hw.vu);
                }
            } break;
            case CMD_DIRECT: {
                // iris_debug(vif, "vif{}: DIRECT({:04x})", vif->id, data & 0xffff);

                int imm = data & 0xffff;

                if (imm == 0) {
                    imm = 0x10000;
                }

                vif->state = VIF_RECV_DATA;
                vif->pending_words = imm * 4;
                vif->shift = 0;
            } break;
            case CMD_DIRECTHL: {
                // iris_debug(vif, "vif{}: DIRECTHL({:04x})", vif->id, data & 0xffff);

                int imm = data & 0xffff;

                if (imm == 0) {
                    imm = 0x10000;
                }

                vif->state = VIF_RECV_DATA;
                vif->pending_words = imm * 4;
                vif->shift = 0;
            } break;

            // UNPACK commands
            case 0x60: case 0x61: case 0x62: case 0x63:
            case 0x64: case 0x65: case 0x66: case 0x67:
            case 0x68: case 0x69: case 0x6a: case 0x6b:
            case 0x6c: case 0x6d: case 0x6e: case 0x6f:
            case 0x70: case 0x71: case 0x72: case 0x73:
            case 0x74: case 0x75: case 0x76: case 0x77:
            case 0x78: case 0x79: case 0x7a: case 0x7b:
            case 0x7c: case 0x7d: case 0x7e: case 0x7f: {
                vif->unpack_fmt = (data >> 24) & 0xf;
                vif->unpack_usn = (data >> 14) & 1;
                vif->unpack_num = (data >> 16) & 0xff;
                vif->unpack_cl = vif->cycle & 0xff;
                vif->unpack_wl = (vif->cycle >> 8) & 0xff;
                vif->unpack_mask = (data >> 28) & 1;
                vif->unpack_cycle = 0;

                int vl = (data >> 24) & 3;
                int vn = (data >> 26) & 3;
                int flg = (data >> 15) & 1;
                int addr = data & 0x3ff;

                if (!vif->unpack_num) vif->unpack_num = 256;
                if (flg) addr += vif->tops;

                int num = vif->unpack_num;
                int cl = vif->unpack_cl;
                int wl = vif->unpack_wl;
                int filling = cl < wl;

                vif->unpack_wcount = num;

                int read_num = num;

                if (filling) {
                    int rem = num % wl;

                    read_num = cl * (num / wl) + (rem > cl ? cl : rem);
                    vif->unpack_skip = 0;
                } else {
                    vif->unpack_skip = cl - wl;
                }

                uint32_t pack_size = 16;

                if ((vl == 3 && vn == 3) == 0)
                    pack_size = (32 >> vl) * (vn + 1);

                vif->pending_words = pack_size * read_num;
                vif->pending_words = (vif->pending_words + 0x1F) & ~0x1F;
                vif->pending_words /= 32;

                vif->unpack_num = read_num;

                vif->unpack_shift = 0;
                vif->shift = 0;
                vif->addr = addr;

                // iris_debug(vif, "vif{}: UNPACK {:02x} fmt={:02x} flg={} num={:02x} read={} addr={:08x} tops={:08x} usn={} wr={} cl={} wl={} mode={}", vif->id, data >> 24, vif->unpack_fmt, flg, num, read_num, addr, vif->tops, vif->unpack_usn, vif->pending_words, cl, wl, vif->mode);

                vif->unpack_odd_start = vif->stream_words & 1;

                if (vif->pending_words == 0) {
                    vif_finish_empty_unpack(vif);
                } else {
                    vif->state = VIF_RECV_DATA;
                }
            } break;
            default: {
                iris_warning(vif, "vif{}: Unhandled command {:02x} (code={:08x})",
                    vif->id, vif->cmd & 0x7f, data);
            } break;
        }
    } else {
        if (vif->role == VIF_ROLE_FRONT && vif_command_carries_bulk_data(vif->cmd)) {
            if (vif->cmd == CMD_DIRECT || vif->cmd == CMD_DIRECTHL) {
                vif->data.u32[vif->shift++] = data;

                if (vif->shift == 4) {
                    gif::scan_front_qwords(vif->hw.gif, gif::PATH2, (const uint8_t*)&vif->data, 1);

                    vif->shift = 0;
                }
            }

            vif_front_skip_words(vif, 1);

            return;
        }

        switch (vif->cmd) {
            case CMD_STMASK: {
                vif->mask = data;
                vif->state = VIF_IDLE;
            } break;
            case CMD_STROW: {
                vif->r[4 - (vif->pending_words--)] = data;

                if (!vif->pending_words) {
                    vif->state = VIF_IDLE;
                }
            } break;
            case CMD_STCOL: {
                vif->c[4 - (vif->pending_words--)] = data;

                if (!vif->pending_words) {
                    vif->state = VIF_IDLE;
                }
            } break;
            case CMD_MPG: {
                if (!vif->shift) {
                    vif->data.u32[vif->shift++] = data;
                } else {
                    vif->data.u32[1] = data;

                    // iris_debug(vif, "vif{}: Writing {:08x} {:08x} to MicroMem addr={:04x}", vif->id, vif->data.u32[0], vif->data.u32[1], vif->addr);

                    vu::upload_micro_word(vif->hw.vu, vif->addr++, vif->data.u64[0]);

                    vif->shift = 0;
                }

                if (!(--vif->pending_words)) {
                    vu::end_micro_upload(vif->hw.vu);

                    vif->state = VIF_IDLE;
                }
            } break;
            case CMD_DIRECTHL:
            case CMD_DIRECT: {
                vif->data.u32[vif->shift++] = data;

                vif->pending_words--;

                if (vif->shift == 4) {
                    // iris_debug(vif, "vif{}: Writing {:08x} {:08x} {:08x} {:08x} to GIF FIFO pending={}", vif->id, vif->data.u32[3], vif->data.u32[2], vif->data.u32[1], vif->data.u32[0], vif->pending_words);
                    gif::fifo_write(vif->hw.gif, vif->data, gif::PATH2);

                    vif->shift = 0;
                }

                if (!vif->pending_words) {
                    // iris_debug(vif, "vif{}: DIRECT complete", vif->id);

                    vif->state = VIF_IDLE;
                }
            } break;

            case 0x60: case 0x61: case 0x62: case 0x63:
            case 0x64: case 0x65: case 0x66: case 0x67:
            case 0x68: case 0x69: case 0x6a: case 0x6b:
            case 0x6c: case 0x6d: case 0x6e: case 0x6f:
            case 0x70: case 0x71: case 0x72: case 0x73:
            case 0x74: case 0x75: case 0x76: case 0x77:
            case 0x78: case 0x79: case 0x7a: case 0x7b:
            case 0x7c: case 0x7d: case 0x7e: case 0x7f: {
                switch (vif->unpack_fmt) {
                    // S-32
                    case 0x00: {
                        vif->data.u32[0] = data;
                        vif->data.u32[1] = data;
                        vif->data.u32[2] = data;
                        vif->data.u32[3] = data;

                        vif_write_vu_mem(vif, vif->data);
                    } break;

                    // S-16
                    case 0x01: {
                        for (int i = 0; i < 2; i++) {
                            uint128_t q = { 0 };

                            q.u32[0] = (data >> (i * 16)) & 0xffff;

                            if (!vif->unpack_usn) {
                                q.u32[0] = (int32_t)((int16_t)q.u32[0]);
                            }

                            q.u32[1] = q.u32[0];
                            q.u32[2] = q.u32[0];
                            q.u32[3] = q.u32[0];

                            vif_write_vu_mem(vif, q);

                            vif->unpack_num--;

                            if (!vif->unpack_num)
                                break;
                        }
                    } break;

                    // S-8
                    case 0x02: {
                        for (int i = 0; i < 4; i++) {
                            uint128_t q = { 0 };

                            q.u32[0] = (data >> (i * 8)) & 0xff;

                            if (!vif->unpack_usn) {
                                q.u32[0] = (int32_t)((int8_t)q.u32[0]);
                            }

                            q.u32[1] = q.u32[0];
                            q.u32[2] = q.u32[0];
                            q.u32[3] = q.u32[0];

                            vif_write_vu_mem(vif, q);

                            vif->unpack_num--;

                            if (!vif->unpack_num)
                                break;
                        }
                    } break;

                    // V2-32
                    case 0x04: {
                        vif->unpack_buf[vif->shift++] = data;

                        if (vif->shift == 2) {
                            uint128_t q = { 0 };

                            q.u32[0] = vif->unpack_buf[0];
                            q.u32[1] = vif->unpack_buf[1];
                            q.u32[2] = vif->unpack_buf[0];
                            q.u32[3] = vif->unpack_odd_start ? 0 : vif->unpack_buf[1];

                            vif_write_vu_mem(vif, q);

                            vif->shift = 0;

                            vif->unpack_num--;

                            if (!vif->unpack_num)
                                break;
                        }
                    } break;

                    // V2-16
                    case 0x05: {
                        uint128_t q = { 0 };

                        q.u32[0] = data & 0xffff;
                        q.u32[1] = data >> 16;

                        if (!vif->unpack_usn) {
                            q.u32[0] = (int32_t)((int16_t)q.u32[0]);
                            q.u32[1] = (int32_t)((int16_t)q.u32[1]);
                        }

                        q.u32[2] = q.u32[0];
                        q.u32[3] = q.u32[1];

                        vif_write_vu_mem(vif, q);

                        vif->unpack_num--;

                        if (!vif->unpack_num)
                            break;
                    } break;

                    // V2-8
                    case 0x06: {
                        for (int i = 0; i < 2; i++) {
                            uint128_t q = { 0 };
                            uint16_t d = data >> (i * 16);

                            q.u32[0] = d & 0xff;
                            q.u32[1] = d >> 8;

                            if (!vif->unpack_usn) {
                                q.u32[0] = (int32_t)((int8_t)q.u32[0]);
                                q.u32[1] = (int32_t)((int8_t)q.u32[1]);
                            }

                            q.u32[2] = q.u32[0];
                            q.u32[3] = q.u32[1];

                            vif_write_vu_mem(vif, q);

                            vif->unpack_num--;

                            if (!vif->unpack_num)
                                break;
                        }
                    } break;

                    // V3-32
                    case 0x08: {
                        vif->unpack_buf[vif->shift++] = data;

                        if (vif->shift == 3) {
                            uint128_t q = { 0 };

                            q.u32[0] = vif->unpack_buf[0];
                            q.u32[1] = vif->unpack_buf[1];
                            q.u32[2] = vif->unpack_buf[2];

                            vif_write_vu_mem(vif, q);

                            vif->shift = 0;
                            vif->unpack_num--;

                            if (!vif->unpack_num)
                                break;
                        }
                    } break;

                    // V3-16
                    case 0x09: {
                        vif->unpack_buf[vif->shift++] = data;

                        if (vif->shift == (vif->unpack_shift ? 1 : 2)) {
                            uint128_t q = { 0 };

                            if (!vif->unpack_shift) {
                                q.u32[0] = vif->unpack_buf[0] & 0xffff;
                                q.u32[1] = (vif->unpack_buf[0] >> 16) & 0xffff;
                                q.u32[2] = vif->unpack_buf[1] & 0xffff;
                            } else {
                                q.u32[0] = vif->unpack_data;
                                q.u32[1] = vif->unpack_buf[0] & 0xffff;
                                q.u32[2] = vif->unpack_buf[0] >> 16;
                            }

                            if (!vif->unpack_usn) {
                                q.u32[0] = (int32_t)((int16_t)q.u32[0]);
                                q.u32[1] = (int32_t)((int16_t)q.u32[1]);
                                q.u32[2] = (int32_t)((int16_t)q.u32[2]);
                            }

                            vif_write_vu_mem(vif, q);

                            vif->shift = 0;
                            vif->unpack_num--;
                            vif->unpack_shift ^= 1;
                            vif->unpack_data = vif->unpack_buf[1] >> 16;

                            if (!vif->unpack_num)
                                break;
                        }
                    } break;

                    // V3-8 (disgusting)
                    case 0x0a: {
                        uint128_t q = { 0 };

                        switch (vif->unpack_shift) {
                            case 0: {
                                q.u32[0] = data & 0xff;
                                q.u32[1] = (data >> 8) & 0xff;
                                q.u32[2] = (data >> 16) & 0xff;

                                vif->unpack_data = data >> 24;
                                vif->unpack_shift++;

                                if (!vif->unpack_usn) {
                                    q.u32[0] = (int32_t)((int8_t)q.u32[0]);
                                    q.u32[1] = (int32_t)((int8_t)q.u32[1]);
                                    q.u32[2] = (int32_t)((int8_t)q.u32[2]);
                                }

                                vif_write_vu_mem(vif, q);

                                vif->unpack_num--;

                                if (!vif->unpack_num)
                                    break;
                            } break;

                            case 1: {
                                q.u32[0] = vif->unpack_data;
                                q.u32[1] = data & 0xff;
                                q.u32[2] = (data >> 8) & 0xff;

                                vif->unpack_data = data >> 16;
                                vif->unpack_shift++;

                                if (!vif->unpack_usn) {
                                    q.u32[0] = (int32_t)((int8_t)q.u32[0]);
                                    q.u32[1] = (int32_t)((int8_t)q.u32[1]);
                                    q.u32[2] = (int32_t)((int8_t)q.u32[2]);
                                }

                                vif_write_vu_mem(vif, q);

                                vif->unpack_num--;

                                if (!vif->unpack_num)
                                    break;
                            } break;

                            case 2: {
                                q.u32[0] = vif->unpack_data & 0xff;
                                q.u32[1] = (vif->unpack_data >> 8) & 0xff;
                                q.u32[2] = data & 0xff;

                                vif->unpack_data = (data >> 8) & 0xffffff;
                                vif->unpack_shift++;

                                if (!vif->unpack_usn) {
                                    q.u32[0] = (int32_t)((int8_t)q.u32[0]);
                                    q.u32[1] = (int32_t)((int8_t)q.u32[1]);
                                    q.u32[2] = (int32_t)((int8_t)q.u32[2]);
                                }

                                vif_write_vu_mem(vif, q);

                                vif->unpack_num--;

                                if (!vif->unpack_num)
                                    break;

                                q.u32[0] = (data >> 8) & 0xff;
                                q.u32[1] = (data >> 16) & 0xff;
                                q.u32[2] = (data >> 24) & 0xff;

                                vif->unpack_shift = 0;

                                if (!vif->unpack_usn) {
                                    q.u32[0] = (int32_t)((int8_t)q.u32[0]);
                                    q.u32[1] = (int32_t)((int8_t)q.u32[1]);
                                    q.u32[2] = (int32_t)((int8_t)q.u32[2]);
                                }

                                vif_write_vu_mem(vif, q);

                                vif->unpack_num--;

                                if (!vif->unpack_num)
                                    break;
                            } break;
                        }
                    } break;

                    // V4-32
                    case 0x0c: {
                        vif->unpack_buf[vif->shift++] = data;

                        if (vif->shift == 4) {
                            uint128_t q = { 0 };

                            q.u32[0] = vif->unpack_buf[0];
                            q.u32[1] = vif->unpack_buf[1];
                            q.u32[2] = vif->unpack_buf[2];
                            q.u32[3] = vif->unpack_buf[3];

                            vif_write_vu_mem(vif, q);

                            vif->shift = 0;
                        }
                    } break;

                    // V4-16
                    case 0x0d: {
                        vif->unpack_buf[vif->shift++] = data;

                        if (vif->shift == 2) {
                            uint128_t q = { 0 };

                            q.u32[0] = vif->unpack_buf[0] & 0xffff;
                            q.u32[1] = vif->unpack_buf[0] >> 16;
                            q.u32[2] = vif->unpack_buf[1] & 0xffff;
                            q.u32[3] = vif->unpack_buf[1] >> 16;

                            if (!vif->unpack_usn) {
                                q.u32[0] = (int32_t)((int16_t)q.u32[0]);
                                q.u32[1] = (int32_t)((int16_t)q.u32[1]);
                                q.u32[2] = (int32_t)((int16_t)q.u32[2]);
                                q.u32[3] = (int32_t)((int16_t)q.u32[3]);
                            }

                            vif_write_vu_mem(vif, q);

                            vif->shift = 0;
                        }
                    } break;

                    // V4-8
                    case 0x0e: {
                        uint128_t q = { 0 };

                        q.u32[0] = data & 0xff;
                        q.u32[1] = (data >> 8) & 0xff;
                        q.u32[2] = (data >> 16) & 0xff;
                        q.u32[3] = (data >> 24) & 0xff;

                        if (!vif->unpack_usn) {
                            q.u32[0] = (int32_t)((int8_t)q.u32[0]);
                            q.u32[1] = (int32_t)((int8_t)q.u32[1]);
                            q.u32[2] = (int32_t)((int8_t)q.u32[2]);
                            q.u32[3] = (int32_t)((int8_t)q.u32[3]);
                        }

                        vif_write_vu_mem(vif, q);
                    } break;

                    // V4-5
                    case 0x0f: {
                        uint128_t q = { 0 };

                        for (int i = 0; i < 2; i++) {
                            uint16_t c = (data >> (i * 16)) & 0xffff;

                            q.u32[0] = ((c >> 0) & 0x1f) << 3;
                            q.u32[1] = ((c >> 5) & 0x1f) << 3;
                            q.u32[2] = ((c >> 10) & 0x1f) << 3;
                            q.u32[3] = ((c >> 15) & 1) << 7;

                            vif_write_vu_mem(vif, q);

                            vif->unpack_num--;

                            if (!vif->unpack_num)
                                break;
                        }
                    } break;

                    default: {
                        iris_fatal_error(vif, "vif{}: Unimplemented unpack format {:02x}", vif->id, vif->unpack_fmt);
                    } break;
                }

                if (!(--vif->pending_words)) {
                    vif->state = VIF_IDLE;
                }
            } break;
        }
    }
}

static inline void vif_write_word(Vif* vif, uint32_t data) {
    vif_handle_fifo_write(vif, data);

    if (vif->role == VIF_ROLE_FRONT) {
        mtvu::push_vif_words(vif->hw.mtvu, (const uint8_t*)&data, 1);
    }
}

static inline uint32_t vif_read_row(Vif* vif, int index) {
    if (vif->role == VIF_ROLE_FRONT) {
        return mtvu::read_vif1_row(vif->hw.mtvu, index);
    }

    return vif->r[index];
}

void write_fbrst(Vif* vif, uint32_t data) {
    if (data & FBRST_RST) {
        vif->state = VIF_IDLE;
        vif->pending_words = 0;
        vif->unpack_shift = 0;
        vif->shift = 0;
        vif->stream_words = 0;
        vif->dreq = 1;
        vif->stat &= ~STAT_STALLS;
    }

    if (data & FBRST_FBK) {
        vif->stat |= STAT_VFS;
    }

    if (data & FBRST_STP) {
        vif->stat |= STAT_VSS;
    }

    if (data & FBRST_STC) {
        vif->stat &= ~STAT_STALLS;
        vif->dreq = 1;
    }
}

uint64_t read32(Vif* vif, uint32_t addr) {
    switch (addr) {
        // VIF0 registers
        case 0x10003800: return vif->stat;
        case 0x10003810: return 0;
        case 0x10003820: return vif->err;
        case 0x10003830: return vif->mark;
        case 0x10003840: return vif->cycle;
        case 0x10003850: return vif->mode;
        case 0x10003860: return vif->num;
        case 0x10003870: return vif->mask;
        case 0x10003880: return vif->code;
        case 0x10003890: return vif->itops;
        case 0x100038d0: return vif->itop;
        case 0x10003900: return vif->r[0];
        case 0x10003910: return vif->r[1];
        case 0x10003920: return vif->r[2];
        case 0x10003930: return vif->r[3];
        case 0x10003940: return vif->c[0];
        case 0x10003950: return vif->c[1];
        case 0x10003960: return vif->c[2];
        case 0x10003970: return vif->c[3];

        // VIF1 registers
        case 0x10003c00: {
            uint32_t stat = vif->stat;

            if (vif->fdr) {
                uint32_t fqc = gif::download_remaining(vif->hw.gif);

                if (fqc > 16) {
                    fqc = 16;
                }

                stat |= STAT_FDR | (fqc << 24);
            }
            
            return stat; 
        } break;
        case 0x10003c10: return 0;
        case 0x10003c20: return vif->err;
        case 0x10003c30: return vif->mark;
        case 0x10003c40: return vif->cycle;
        case 0x10003c50: return vif->mode;
        case 0x10003c60: return vif->num;
        case 0x10003c70: return vif->mask;
        case 0x10003c80: return vif->code;
        case 0x10003c90: return vif->itops;
        case 0x10003ca0: return vif->base;
        case 0x10003cb0: return vif->ofst;
        case 0x10003cc0: return vif->tops;
        case 0x10003cd0: return vif->itop;
        case 0x10003ce0: return vif->top;
        case 0x10003d00: return vif_read_row(vif, 0);
        case 0x10003d10: return vif_read_row(vif, 1);
        case 0x10003d20: return vif_read_row(vif, 2);
        case 0x10003d30: return vif_read_row(vif, 3);
        case 0x10003d40: return vif->c[0];
        case 0x10003d50: return vif->c[1];
        case 0x10003d60: return vif->c[2];
        case 0x10003d70: return vif->c[3];

        default: {
            if (vif_is_fifo(addr))
                break;

            iris_fatal_error(vif, "vif{}: Unhandled 32-bit read to {:08x}", vif->id, addr);
        } break;
    }

    return 0;
}

void write32(Vif* vif, uint32_t addr, uint64_t data) {
    switch (addr) {
        // VIF0 registers
        case 0x10003810: {
            write_fbrst(vif, data);

            ee::dmac::handle_vif0_transfer(vif->hw.dmac);
        } break;

        case 0x10003820: vif->err = data; break;
        case 0x10003830: vif->stat &= ~0x40; break;

        // VIF1 registers
        // Only FDR is writable, the rest of the status is owned by the VIF
        case 0x10003c00: {
            int fdr = (data & STAT_FDR) != 0;

            vif->stat = (vif->stat & ~STAT_FDR) | (data & STAT_FDR);

            if (vif->fdr && !fdr && vif->hw.dmac) {
                ee::dmac::vif1_read_abort(vif->hw.dmac);
            }

            vif->fdr = fdr;
        } break;
        case 0x10003c10: {
            write_fbrst(vif, data);

            if (data & 1) {
                gif::set_path3_mask(vif->hw.gif, 0);
            }

            if (vif->role == VIF_ROLE_FRONT) {
                mtvu::push_vif_fbrst(vif->hw.mtvu, (uint32_t)data);
            }

            ee::dmac::handle_vif1_transfer(vif->hw.dmac);
        } break;

        case 0x10003c20: vif->err = data; break;
        case 0x10003c30: vif->stat &= ~0x40; break;
        case 0x10003c80: /* Unknown */ break;

        default: {
            if (vif_is_fifo(addr)) {
                vif_write_word(vif, data);

                break;
            }

            iris_debug(vif, "vif{}: Unhandled 32-bit write to {:08x}", vif->id, addr);
        } break;
    }
}

uint128_t read128(Vif* vif, uint32_t addr) {
    if (!vif_is_fifo(addr))
        iris_fatal_error(vif, "vif{}: Unhandled 128-bit read to {:08x}", vif->id, addr);

    uint128_t data = {};

    if (vif->id == 1 && vif->fdr) {
        gif::read_download(vif->hw.gif, &data, 1);
    }

    return data;
}

void write128(Vif* vif, uint32_t addr, uint128_t data) {
    if (!vif_is_fifo(addr)) {
        iris_debug(vif, "vif{}: Unhandled 128-bit write to {:08x}", vif->id, addr);

        return;
    }

    for (int i = 0; i < 4; i++) {
        vif_handle_fifo_write(vif, data.u32[i]);
    }

    if (vif->role == VIF_ROLE_FRONT) {
        mtvu::push_vif_words(vif->hw.mtvu, (const uint8_t*)&data, 4);
    }
}

uint32_t fifo_read(Vif* vif) {
    // iris_debug(vif, "vif{}: 32-bit FIFO read", vif->id);

    return 0;
}

void fifo_write(Vif* vif, uint32_t data) {
    vif_write_word(vif, data);
}

int get_dreq(Vif* vif) {
    if (vif->stat & STAT_VFS) {
        return 0;
    }

    if ((vif->stat & STAT_VSS) && vif->state == VIF_IDLE) {
        return 0;
    }

    return vif->dreq;
}

static void consume_direct_qwords(Vif* vif, uint32_t qwords, uint128_t last) {
    profile::count(profile::VIF1_DIRECT_WORDS, (uint64_t)qwords * 4);

    vif->data = last;
    vif->pending_words -= (int)(qwords * 4);

    if (!vif->pending_words) {
        vif->state = VIF_IDLE;
    }
}

void write_direct_qwords(Vif* vif, const uint8_t* data, uint32_t qwords) {
    if (vif->role == VIF_ROLE_FRONT) {
        gif::scan_front_qwords(vif->hw.gif, gif::PATH2, data, qwords);

        vif_front_skip_words(vif, qwords * 4);

        mtvu::push_vif_words(vif->hw.mtvu, data, qwords * 4);

        return;
    }

    uint128_t last;

    memcpy(&last, data + (size_t)(qwords - 1) * 16, sizeof(last));

    gif::fifo_write_qwords(vif->hw.gif, data, qwords, gif::PATH2);

    vif->stream_words += qwords * 4;

    consume_direct_qwords(vif, qwords, last);
}

static inline bool vif_bulk_check_enabled() {
    return false;
}

static inline uint32_t vif_unpack_vertex_words(uint32_t fmt) {
    switch (fmt) {
        case UNPACK_S_32: return 1;
        case UNPACK_V2_32: return 2;
        case UNPACK_V2_16: return 1;
        case UNPACK_V3_32: return 3;
        case UNPACK_V4_32: return 4;
        case UNPACK_V4_16: return 2;
        case UNPACK_V4_8: return 1;
    }

    return 0;
}

static inline bool vif_unpack_counts_vertices(uint32_t fmt) {
    return fmt == UNPACK_V2_32 || fmt == UNPACK_V2_16 || fmt == UNPACK_V3_32;
}

static inline bool vif_unpack_is_simple(const Vif* vif) {
    if (vif->unpack_mask || vif->mode != 0) {
        return false;
    }

    if (vif->unpack_cl != vif->unpack_wl || vif->unpack_wl == 0) {
        return false;
    }

    return vif_unpack_vertex_words(vif->unpack_fmt) != 0;
}

static inline uint32_t vif_extend16(uint32_t value, bool sign_extend) {
    if (!sign_extend) {
        return value;
    }

    return (uint32_t)(int32_t)(int16_t)value;
}

static inline uint32_t vif_extend8(uint32_t value, bool sign_extend) {
    if (!sign_extend) {
        return value;
    }

    return (uint32_t)(int32_t)(int8_t)value;
}

static inline uint128_t vif_decode_vertex(uint32_t fmt, const uint8_t* source, bool sign_extend, bool odd_start) {
    uint128_t q = { 0 };

    switch (fmt) {
        case UNPACK_S_32: {
            uint32_t word;

            memcpy(&word, source, sizeof(word));

            q.u32[0] = word;
            q.u32[1] = word;
            q.u32[2] = word;
            q.u32[3] = word;
        } break;

        case UNPACK_V2_32: {
            memcpy(&q.u32[0], source, 8);

            q.u32[2] = q.u32[0];
            q.u32[3] = odd_start ? 0 : q.u32[1];
        } break;

        case UNPACK_V3_32: {
            memcpy(&q.u32[0], source, 12);
        } break;

        case UNPACK_V4_32: {
            memcpy(&q.u32[0], source, 16);
        } break;

        case UNPACK_V2_16: {
            uint32_t word;

            memcpy(&word, source, sizeof(word));

            q.u32[0] = vif_extend16(word & 0xffff, sign_extend);
            q.u32[1] = vif_extend16(word >> 16, sign_extend);
            q.u32[2] = q.u32[0];
            q.u32[3] = q.u32[1];
        } break;

        case UNPACK_V4_16: {
            uint32_t words[2];

            memcpy(words, source, sizeof(words));

            q.u32[0] = vif_extend16(words[0] & 0xffff, sign_extend);
            q.u32[1] = vif_extend16(words[0] >> 16, sign_extend);
            q.u32[2] = vif_extend16(words[1] & 0xffff, sign_extend);
            q.u32[3] = vif_extend16(words[1] >> 16, sign_extend);
        } break;

        case UNPACK_V4_8: {
            q.u32[0] = vif_extend8(source[0], sign_extend);
            q.u32[1] = vif_extend8(source[1], sign_extend);
            q.u32[2] = vif_extend8(source[2], sign_extend);
            q.u32[3] = vif_extend8(source[3], sign_extend);
        } break;
    }

    return q;
}

static void vif_unpack_finish_span(Vif* vif, const uint8_t* data, uint32_t vertices, const uint128_t& last) {
    uint32_t fmt = vif->unpack_fmt;
    uint32_t per_vertex = vif_unpack_vertex_words(fmt);
    uint32_t consumed = vertices * per_vertex;

    if (per_vertex > 1) {
        memcpy(vif->unpack_buf, data + (size_t)(consumed - per_vertex) * 4, (size_t)per_vertex * 4);
    }

    if (fmt == UNPACK_S_32) {
        vif->data = last;
    }

    if (vif_unpack_counts_vertices(fmt)) {
        vif->unpack_num -= vertices;
    }

    vif->pending_words -= (int)consumed;

    if (!vif->pending_words) {
        vif->state = VIF_IDLE;
    }
}

template <uint32_t FMT>
static uint128_t vif_unpack_simple_run(Vif* vif, const uint8_t* data, uint32_t vertices) {
    constexpr uint32_t per_vertex = FMT == UNPACK_V4_32 ? 4 : FMT == UNPACK_V3_32 ? 3 : (FMT == UNPACK_V2_32 || FMT == UNPACK_V4_16) ? 2 : 1;

    uint128_t* vu_mem = vu::get_vu_mem_ptr(vif->hw.vu, 0);
    uint32_t mask = vu::get_vu_mem_size(vif->hw.vu);
    uint32_t addr = vif->addr;
    bool sign_extend = !vif->unpack_usn;
    bool odd_start = vif->unpack_odd_start;

    uint128_t last = { 0 };
    uint32_t vertex = 0;

#ifdef _EE_USE_INTRINSICS
    if constexpr (FMT == UNPACK_V3_32 || FMT == UNPACK_V2_32 || FMT == UNPACK_V4_32) {
        const __m128i xyz = _mm_setr_epi32(-1, -1, -1, 0);

        while (vertex + 4 < vertices && (addr & mask) + 4 <= mask + 1) {
            const __m128i* source = (const __m128i*)(data + (size_t)vertex * per_vertex * 4);
            __m128i* dest = (__m128i*)&vu_mem[addr & mask];

            if constexpr (FMT == UNPACK_V3_32) {
                __m128i a = _mm_loadu_si128(source);
                __m128i b = _mm_loadu_si128(source + 1);
                __m128i c = _mm_loadu_si128(source + 2);

                _mm_storeu_si128(dest, _mm_and_si128(a, xyz));
                _mm_storeu_si128(dest + 1, _mm_and_si128(_mm_alignr_epi8(b, a, 12), xyz));
                _mm_storeu_si128(dest + 2, _mm_and_si128(_mm_alignr_epi8(c, b, 8), xyz));
                _mm_storeu_si128(dest + 3, _mm_srli_si128(c, 4));
            } else if constexpr (FMT == UNPACK_V2_32) {
                __m128i a = _mm_loadu_si128(source);
                __m128i b = _mm_loadu_si128(source + 1);

                const __m128i w = odd_start ? xyz : _mm_set1_epi32(-1);

                _mm_storeu_si128(dest, _mm_and_si128(_mm_shuffle_epi32(a, 0x44), w));
                _mm_storeu_si128(dest + 1, _mm_and_si128(_mm_shuffle_epi32(a, 0xee), w));
                _mm_storeu_si128(dest + 2, _mm_and_si128(_mm_shuffle_epi32(b, 0x44), w));
                _mm_storeu_si128(dest + 3, _mm_and_si128(_mm_shuffle_epi32(b, 0xee), w));
            } else {
                _mm_storeu_si128(dest, _mm_loadu_si128(source));
                _mm_storeu_si128(dest + 1, _mm_loadu_si128(source + 1));
                _mm_storeu_si128(dest + 2, _mm_loadu_si128(source + 2));
                _mm_storeu_si128(dest + 3, _mm_loadu_si128(source + 3));
            }

            vertex += 4;
            addr += 4;
        }
    }
#endif

    for (; vertex < vertices; vertex++) {
        last = vif_decode_vertex(FMT, data + (size_t)vertex * per_vertex * 4, sign_extend, odd_start);

        vu_mem[addr & mask] = last;

        addr++;
    }

    vif->addr = addr;

    return last;
}

static uint32_t vif_unpack_simple(Vif* vif, const uint8_t* data, uint32_t words) {
    uint32_t per_vertex = vif_unpack_vertex_words(vif->unpack_fmt);
    uint32_t vertices = words / per_vertex;

    if (!vertices) {
        return 0;
    }

    uint128_t last;

    switch (vif->unpack_fmt) {
        case UNPACK_S_32: last = vif_unpack_simple_run<UNPACK_S_32>(vif, data, vertices); break;
        case UNPACK_V2_32: last = vif_unpack_simple_run<UNPACK_V2_32>(vif, data, vertices); break;
        case UNPACK_V2_16: last = vif_unpack_simple_run<UNPACK_V2_16>(vif, data, vertices); break;
        case UNPACK_V3_32: last = vif_unpack_simple_run<UNPACK_V3_32>(vif, data, vertices); break;
        case UNPACK_V4_32: last = vif_unpack_simple_run<UNPACK_V4_32>(vif, data, vertices); break;
        case UNPACK_V4_16: last = vif_unpack_simple_run<UNPACK_V4_16>(vif, data, vertices); break;
        default: last = vif_unpack_simple_run<UNPACK_V4_8>(vif, data, vertices); break;
    }
    vif->unpack_cycle = (int)(((uint32_t)vif->unpack_cycle + vertices) % vif->unpack_wl);
    vif->unpack_wcount -= (int)vertices;

    vif_unpack_finish_span(vif, data, vertices, last);

    return vertices * per_vertex;
}

struct VifLaneMasks {
    uint32_t data[4][4];
    uint32_t row[4][4];
    uint32_t keep[4][4];
    uint32_t column[4][4];
};

struct VifLaneByte {
    uint32_t data[4];
    uint32_t row[4];
    uint32_t keep[4];
    uint32_t column[4];
};

static constexpr std::array <VifLaneByte, 256> vif_build_lane_bytes() {
    std::array <VifLaneByte, 256> table = {};

    for (uint32_t byte = 0; byte < 256; byte++) {
        for (int i = 0; i < 4; i++) {
            uint32_t source = (byte >> (i * 2)) & 3;

            table[byte].data[i] = source == VIF_COMPONENT_DATA ? ~0u : 0;
            table[byte].row[i] = source == VIF_COMPONENT_ROW ? ~0u : 0;
            table[byte].keep[i] = source == VIF_COMPONENT_KEEP ? ~0u : 0;
            table[byte].column[i] = source == VIF_COMPONENT_COLUMN ? ~0u : 0;
        }
    }

    return table;
}

static constexpr std::array <VifLaneByte, 256> vif_lane_bytes = vif_build_lane_bytes();

static inline void vif_lane_masks(const Vif* vif, VifLaneMasks* m) {
    for (int key = 0; key < 4; key++) {
        const VifLaneByte& lanes = vif_lane_bytes[(vif->mask >> (key * 8)) & 0xff];

        for (int i = 0; i < 4; i++) {
            m->data[key][i] = lanes.data[i];
            m->row[key][i] = lanes.row[i];
            m->keep[key][i] = lanes.keep[i];
            m->column[key][i] = lanes.column[i] & vif->c[key];
        }
    }
}

template <uint32_t MODE, uint32_t FMT, bool MASKED>
static uint128_t vif_unpack_masked(Vif* vif, const uint8_t* data, uint32_t vertices) {
    constexpr uint32_t per_vertex = FMT == UNPACK_V4_32 ? 4 : FMT == UNPACK_V3_32 ? 3 : (FMT == UNPACK_V2_32 || FMT == UNPACK_V4_16) ? 2 : 1;

    VifLaneMasks lanes;

    const VifLaneMasks* m = &lanes;

    if constexpr (MASKED) {
        vif_lane_masks(vif, &lanes);
    }

    uint128_t* memory = vu::get_vu_mem_ptr(vif->hw.vu, 0);
    uint32_t memory_mask = vu::get_vu_mem_size(vif->hw.vu);
    bool sign_extend = !vif->unpack_usn;
    bool odd_start = vif->unpack_odd_start;
    int wl = (int)vif->unpack_wl;
    uint32_t skip = vif->unpack_skip;
    uint32_t addr = vif->addr;
    int cycle = vif->unpack_cycle;

    uint32_t row[4] = { vif->r[0], vif->r[1], vif->r[2], vif->r[3] };

    uint128_t last = { 0 };

    for (uint32_t vertex = 0; vertex < vertices; vertex++) {
        last = vif_decode_vertex(FMT, data + (size_t)vertex * per_vertex * 4, sign_extend, odd_start);

        int key = cycle > 3 ? 3 : cycle;

        uint128_t& slot = memory[addr & memory_mask];
        uint128_t out;

        for (int i = 0; i < 4; i++) {
            uint32_t d = last.u32[i];
            uint32_t dm = MASKED ? m->data[key][i] : ~0u;

            if constexpr (MODE == 1) {
                d = row[i] + d;
            } else if constexpr (MODE == 2) {
                row[i] += d & dm;
                d = row[i];
            } else if constexpr (MODE == 3) {
                row[i] = (d & dm) | (row[i] & ~dm);
            }

            if constexpr (MASKED) {
                out.u32[i] = (d & dm) | (row[i] & m->row[key][i]) | m->column[key][i] | (slot.u32[i] & m->keep[key][i]);
            } else {
                out.u32[i] = d;
            }
        }

        slot = out;

        addr++;
        cycle++;

        if (cycle == wl) {
            addr += skip;
            cycle = 0;
        }
    }

    vif->addr = addr;
    vif->unpack_cycle = cycle;
    vif->unpack_wcount -= (int)vertices;

    for (int i = 0; i < 4; i++) {
        vif->r[i] = row[i];
    }

    return last;
}

template <uint32_t MODE, bool MASKED>
static uint128_t vif_unpack_masked_format(Vif* vif, const uint8_t* data, uint32_t vertices) {
    switch (vif->unpack_fmt) {
        case UNPACK_S_32: return vif_unpack_masked<MODE, UNPACK_S_32, MASKED>(vif, data, vertices);
        case UNPACK_V2_32: return vif_unpack_masked<MODE, UNPACK_V2_32, MASKED>(vif, data, vertices);
        case UNPACK_V2_16: return vif_unpack_masked<MODE, UNPACK_V2_16, MASKED>(vif, data, vertices);
        case UNPACK_V3_32: return vif_unpack_masked<MODE, UNPACK_V3_32, MASKED>(vif, data, vertices);
        case UNPACK_V4_32: return vif_unpack_masked<MODE, UNPACK_V4_32, MASKED>(vif, data, vertices);
        case UNPACK_V4_16: return vif_unpack_masked<MODE, UNPACK_V4_16, MASKED>(vif, data, vertices);
    }

    return vif_unpack_masked<MODE, UNPACK_V4_8, MASKED>(vif, data, vertices);
}

template <uint32_t MODE>
static uint128_t vif_unpack_masked_mode(Vif* vif, const uint8_t* data, uint32_t vertices) {
    if (vif->unpack_mask) {
        return vif_unpack_masked_format<MODE, true>(vif, data, vertices);
    }

    return vif_unpack_masked_format<MODE, false>(vif, data, vertices);
}

static uint32_t vif_unpack_general(Vif* vif, const uint8_t* data, uint32_t words) {
    uint32_t per_vertex = vif_unpack_vertex_words(vif->unpack_fmt);
    uint32_t vertices = words / per_vertex;

    if (!vertices) {
        return 0;
    }

    uint32_t fmt = vif->unpack_fmt;
    bool sign_extend = !vif->unpack_usn;

    uint128_t last = { 0 };

    if (vif->unpack_cl >= vif->unpack_wl) {
        switch (vif->mode) {
            case 1: last = vif_unpack_masked_mode<1>(vif, data, vertices); break;
            case 2: last = vif_unpack_masked_mode<2>(vif, data, vertices); break;
            case 3: last = vif_unpack_masked_mode<3>(vif, data, vertices); break;
            default: last = vif_unpack_masked_mode<0>(vif, data, vertices); break;
        }
    } else {
        VifVertexWriter writer = vif_begin_vertices(vif);

        for (uint32_t vertex = 0; vertex < vertices; vertex++) {
            const uint8_t* source = data + (size_t)vertex * per_vertex * 4;

            last = vif_decode_vertex(fmt, source, sign_extend, vif->unpack_odd_start);

            vif_write_data_vertex(vif, writer, last);
        }
    }

    profile::count(profile::VIF1_UNPACK_GENERAL_VERTICES, vertices);

    vif_unpack_finish_span(vif, data, vertices, last);

    return vertices * per_vertex;
}

static inline uint32_t vif_unpack_subword_vertices(uint32_t fmt) {
    switch (fmt) {
        case UNPACK_S_16: return 2;
        case UNPACK_S_8: return 4;
        case UNPACK_V2_8: return 2;
        case UNPACK_V4_5: return 2;
    }

    return 0;
}

static inline uint128_t vif_decode_subword(uint32_t fmt, uint32_t word, uint32_t index, bool sign_extend) {
    uint128_t q = { 0 };

    switch (fmt) {
        case UNPACK_S_16: {
            uint32_t value = vif_extend16((word >> (index * 16)) & 0xffff, sign_extend);

            q.u32[0] = value;
            q.u32[1] = value;
            q.u32[2] = value;
            q.u32[3] = value;
        } break;

        case UNPACK_S_8: {
            uint32_t value = vif_extend8((word >> (index * 8)) & 0xff, sign_extend);

            q.u32[0] = value;
            q.u32[1] = value;
            q.u32[2] = value;
            q.u32[3] = value;
        } break;

        case UNPACK_V2_8: {
            uint32_t pair = (word >> (index * 16)) & 0xffff;

            q.u32[0] = vif_extend8(pair & 0xff, sign_extend);
            q.u32[1] = vif_extend8(pair >> 8, sign_extend);
            q.u32[2] = q.u32[0];
            q.u32[3] = q.u32[1];
        } break;

        case UNPACK_V4_5: {
            uint32_t color = (word >> (index * 16)) & 0xffff;

            q.u32[0] = ((color >> 0) & 0x1f) << 3;
            q.u32[1] = ((color >> 5) & 0x1f) << 3;
            q.u32[2] = ((color >> 10) & 0x1f) << 3;
            q.u32[3] = ((color >> 15) & 1) << 7;
        } break;
    }

    return q;
}

static uint32_t vif_unpack_subword(Vif* vif, const uint8_t* data, uint32_t words) {
    uint32_t fmt = vif->unpack_fmt;
    uint32_t per_word = vif_unpack_subword_vertices(fmt);
    bool sign_extend = !vif->unpack_usn;

    VifVertexWriter writer = vif_begin_vertices(vif);

    for (uint32_t index = 0; index < words; index++) {
        uint32_t word;

        memcpy(&word, data + (size_t)index * 4, sizeof(word));

        for (uint32_t i = 0; i < per_word; i++) {
            vif_write_data_vertex(vif, writer, vif_decode_subword(fmt, word, i, sign_extend));

            if (!(--vif->unpack_num)) {
                break;
            }
        }
    }

    vif->pending_words -= (int)words;

    if (!vif->pending_words) {
        vif->state = VIF_IDLE;
    }

    return words;
}

static void vif_unpack_span(Vif* vif, const uint8_t* data, uint32_t count) {
    bool bulk = vif_unpack_vertex_words(vif->unpack_fmt) != 0;
    bool simple = vif_unpack_is_simple(vif);
    bool subword = vif_unpack_subword_vertices(vif->unpack_fmt) != 0;

    uint32_t index = 0;

    while (index < count) {
        if (subword && !vif->shift && vif->pending_words > 0) {
            uint32_t remaining = count - index;
            uint32_t words = remaining < (uint32_t)vif->pending_words ? remaining : (uint32_t)vif->pending_words;

            vif_unpack_subword(vif, data + (size_t)index * 4, words);

            vif->stream_words += words;

            profile::count(profile::VIF1_UNPACK_WORDS, words);

            index += words;

            continue;
        }

        if (bulk && !vif->shift) {
            const uint8_t* source = data + (size_t)index * 4;

            uint32_t remaining = count - index;
            uint32_t consumed = 0;

            if (simple) {
                consumed = vif_unpack_simple(vif, source, remaining);
            } else {
                consumed = vif_unpack_general(vif, source, remaining);
            }

            if (consumed) {
                vif->stream_words += consumed;

                profile::count(profile::VIF1_UNPACK_WORDS, consumed);

                index += consumed;

                continue;
            }
        }

        uint32_t word;

        memcpy(&word, data + (size_t)index * 4, sizeof(word));

        vif_handle_fifo_write(vif, word);

        index++;
    }
}

static void vif_unpack_span_by_word(Vif* vif, const uint8_t* data, uint32_t count) {
    for (uint32_t index = 0; index < count; index++) {
        uint32_t word;

        memcpy(&word, data + (size_t)index * 4, sizeof(word));

        vif_handle_fifo_write(vif, word);
    }
}

static bool vif_unpack_states_match(const Vif* a, const Vif* b) {
    if (a->addr != b->addr || a->pending_words != b->pending_words || a->state != b->state) {
        return false;
    }

    if (a->unpack_cycle != b->unpack_cycle || a->unpack_wcount != b->unpack_wcount || a->unpack_num != b->unpack_num) {
        return false;
    }

    if (a->shift != b->shift || a->unpack_shift != b->unpack_shift || a->unpack_data != b->unpack_data) {
        return false;
    }

    if (memcmp(a->unpack_buf, b->unpack_buf, sizeof(a->unpack_buf))) {
        return false;
    }

    if (memcmp(&a->data, &b->data, sizeof(a->data))) {
        return false;
    }

    return memcmp(a->r, b->r, sizeof(a->r)) == 0;
}

static void vif_unpack_span_checked(Vif* vif, const uint8_t* data, uint32_t count) {
    static std::vector <uint8_t> memory_before;
    static std::vector <uint8_t> memory_bulk;
    static int warnings = 0;

    uint128_t* memory = vu::get_vu_mem_ptr(vif->hw.vu, 0);
    size_t bytes = ((size_t)vu::get_vu_mem_size(vif->hw.vu) + 1) * sizeof(uint128_t);

    memory_before.resize(bytes);
    memory_bulk.resize(bytes);

    Vif before = *vif;

    memcpy(memory_before.data(), memory, bytes);

    vif_unpack_span(vif, data, count);

    Vif bulk = *vif;

    memcpy(memory_bulk.data(), memory, bytes);

    *vif = before;

    memcpy(memory, memory_before.data(), bytes);

    uint64_t counted = profile::counters[profile::VIF1_UNPACK_WORDS];

    vif_unpack_span_by_word(vif, data, count);

    profile::counters[profile::VIF1_UNPACK_WORDS] = counted;

    bool same_state = vif_unpack_states_match(&bulk, vif);
    bool same_memory = memcmp(memory_bulk.data(), memory, bytes) == 0;

    if (same_state && same_memory) {
        return;
    }

    profile::count(profile::VIF1_BULK_CHECK_MISMATCHES);

    if (warnings < 16) {
        warnings++;

        iris_warning(vif, "vif1: bulk unpack differs from the word path fmt={:x} words={} state_matches={} memory_matches={}",
            before.unpack_fmt, count, same_state, same_memory
        );
    }
}

void upload_micro_qwords(Vif* vif, const uint8_t* data, uint32_t qwords) {
    if (vif->role == VIF_ROLE_FRONT) {
        vif_front_skip_words(vif, qwords * 4);

        mtvu::push_vif_words(vif->hw.mtvu, data, qwords * 4);

        return;
    }

    profile::count(profile::VIF1_MPG_WORDS, (uint64_t)qwords * 4);
    profile::count(profile::VIF1_MPG_BULK_QWORDS, qwords);

    uint32_t micro_words = qwords * 2;

    vu::upload_micro_words(vif->hw.vu, vif->addr, data, micro_words);

    memcpy(&vif->data.u64[0], data + (size_t)(micro_words - 1) * sizeof(uint64_t), sizeof(uint64_t));

    vif->addr += micro_words;
    vif->pending_words -= (int)(qwords * 4);
    vif->stream_words += qwords * 4;

    if (!vif->pending_words) {
        vu::end_micro_upload(vif->hw.vu);

        vif->state = VIF_IDLE;
    }
}

void unpack_words(Vif* vif, const uint8_t* data, uint32_t count) {
    if (vif->role == VIF_ROLE_FRONT) {
        vif_front_skip_words(vif, count);

        mtvu::push_vif_words(vif->hw.mtvu, data, count);

        return;
    }

    if (vif_bulk_check_enabled()) {
        vif_unpack_span_checked(vif, data, count);

        return;
    }

    vif_unpack_span(vif, data, count);
}

static inline bool vif_command_batches(uint32_t word, bool allow_gif) {
    if (word & 0x80000000) {
        return false;
    }

    switch ((word >> 24) & 0x7f) {
        case CMD_MSKPATH3:
        case CMD_FLUSHA: {
            return false;
        }

        case CMD_MSCAL:
        case CMD_MSCALF:
        case CMD_MSCNT:
        case CMD_DIRECT:
        case CMD_DIRECTHL: {
            return allow_gif;
        }
    }

    return true;
}

uint32_t write_command_words(Vif* vif, const uint8_t* data, uint32_t count, bool allow_gif) {
    uint32_t index = 0;

    while (index < count) {
        uint32_t word;

        memcpy(&word, data + (size_t)index * 4, sizeof(word));

        if (vif->state == VIF_IDLE) {
            if (!vif_command_batches(word, allow_gif)) {
                break;
            }
        } else if (vif_command_carries_bulk_data(vif->cmd)) {
            break;
        }

        vif_handle_fifo_write(vif, word);

        index++;

        if (!get_dreq(vif)) {
            break;
        }
    }

    if (index && vif->role == VIF_ROLE_FRONT) {
        mtvu::push_vif_words(vif->hw.mtvu, data, index);
    }

    return index;
}

void write_words(Vif* vif, const uint8_t* data, uint32_t count) {
    uint32_t index = 0;

    while (index < count) {
        const uint8_t* source = data + (size_t)index * 4;

        uint32_t remaining = count - index;

        uint32_t direct = direct_qwords_pending(vif);

        if (direct && remaining >= 4) {
            uint32_t qwords = remaining / 4;

            if (qwords > direct) {
                qwords = direct;
            }

            write_direct_qwords(vif, source, qwords);

            index += qwords * 4;

            continue;
        }

        uint32_t unpack = unpack_words_pending(vif);

        if (unpack) {
            uint32_t words = remaining;

            if (words > unpack) {
                words = unpack;
            }

            unpack_words(vif, source, words);

            index += words;

            continue;
        }

        uint32_t mpg = mpg_qwords_pending(vif);

        if (mpg && remaining >= 4) {
            uint32_t qwords = remaining / 4;

            if (qwords > mpg) {
                qwords = mpg;
            }

            upload_micro_qwords(vif, source, qwords);

            index += qwords * 4;

            continue;
        }

        uint32_t word;

        memcpy(&word, source, sizeof(word));

        vif_handle_fifo_write(vif, word);

        index++;
    }
}

#undef printf

}

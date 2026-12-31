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

#define MHSX_EMU_IMPLEMENTATION

#include <algorithm>
#include <cstring>
#include <mutex>
#include <thread>

#include "MhsXEmulatorApi.h"

#include "iris.hpp"
#include "mhsx.hpp"
#include "ps2.hpp"
#include "ee/ee_def.hpp"
#include "ee/vu_def.hpp"
#include "iop/iop_def.hpp"

namespace iris::mhsx {

std::atomic <uint64_t> pending = 0;

static std::atomic <uint64_t> completed = 0;
static std::mutex mutex;
static std::atomic <Instance*> instance = nullptr;
static std::thread::id main_thread;
static bool held = false;
static bool idle = false;

enum Region : uint32_t {
    EE_RAM,
    EE_SCRATCHPAD,
    IOP_RAM,
    IOP_SCRATCHPAD,
    BIOS_ROM,
    SPU2_RAM,
    VU0_CODE,
    VU0_DATA,
    VU1_CODE,
    VU1_DATA,
    REGION_COUNT
};

struct RegionInfo {
    const char* name;
    uint32_t flags;
};

constexpr uint32_t STORAGE_FLAGS = MHSX_EMF_READ | MHSX_EMF_WRITE | MHSX_EMF_RAM | MHSX_EMF_PHYSICAL;
constexpr uint32_t WORK_RAM_FLAGS = STORAGE_FLAGS | MHSX_EMF_SCAN | MHSX_EMF_VOLATILE;

static constexpr RegionInfo regions[REGION_COUNT] = {
    { "EE RAM", WORK_RAM_FLAGS | MHSX_EMF_EXECUTE },
    { "EE Scratchpad", WORK_RAM_FLAGS },
    { "IOP RAM", WORK_RAM_FLAGS | MHSX_EMF_EXECUTE },
    { "IOP Scratchpad", WORK_RAM_FLAGS },
    { "BIOS ROM", MHSX_EMF_READ | MHSX_EMF_EXECUTE | MHSX_EMF_ROM | MHSX_EMF_PHYSICAL },
    { "SPU2 RAM", STORAGE_FLAGS | MHSX_EMF_VOLATILE },
    { "VU0 Micro Memory", STORAGE_FLAGS | MHSX_EMF_EXECUTE },
    { "VU0 Data Memory", STORAGE_FLAGS | MHSX_EMF_VOLATILE },
    { "VU1 Micro Memory", STORAGE_FLAGS | MHSX_EMF_EXECUTE },
    { "VU1 Data Memory", STORAGE_FLAGS | MHSX_EMF_VOLATILE }
};

struct Memory {
    uint8_t* ptr = nullptr;
    uint64_t size = 0;
};

class Access {
public:
    ps2::Ps2* ps2 = nullptr;

    Access() {
        Instance* iris = instance.load(std::memory_order_acquire);

        if (!iris) {
            return;
        }

        const bool emulation_thread = std::this_thread::get_id() == main_thread;

        if (!emulation_thread) {
            pending.fetch_add(1, std::memory_order_acq_rel);

            mutex.lock();

            locked = true;
            iris = instance.load(std::memory_order_acquire);
        }

        const bool ready = iris && iris->ps2 && !iris->ui.loading_file_active;

        if (ready) {
            ps2 = iris->ps2;
        }
    }

    ~Access() {
        if (!locked) {
            return;
        }

        mutex.unlock();

        pending.fetch_sub(1, std::memory_order_acq_rel);
        completed.fetch_add(1, std::memory_order_release);
    }

    Access(const Access&) = delete;
    Access& operator=(const Access&) = delete;

private:
    bool locked = false;
};

void attach(Instance* iris) {
    main_thread = std::this_thread::get_id();

    mutex.lock();

    held = true;

    instance.store(iris, std::memory_order_release);
}

void detach() {
    instance.store(nullptr, std::memory_order_release);

    if (!held) {
        return;
    }

    held = false;

    mutex.unlock();
}

void yield() {
    if (!held) {
        return;
    }

    const uint64_t done = completed.load(std::memory_order_acquire);
    const uint64_t target = done + pending.load(std::memory_order_acquire);

    mutex.unlock();

    while (completed.load(std::memory_order_acquire) < target) {
        std::this_thread::yield();
    }

    mutex.lock();
}

void begin_idle() {
    if (!held || idle) {
        return;
    }

    idle = true;

    mutex.unlock();
}

void end_idle() {
    if (!idle) {
        return;
    }

    idle = false;

    mutex.lock();
}

// helpers
static Memory from_ram(ram::Ram* ram) {
    if (!ram || !ram->buf) {
        return {};
    }

    return { ram->buf, ram->size };
}

static Memory from_bios(bios::Bios* bios) {
    if (!bios || !bios->buf) {
        return {};
    }

    return { bios->buf, (uint64_t)bios->size + 1 };
}

static Memory from_micro_mem(vu::Vu* vu) {
    if (!vu) {
        return {};
    }

    return { (uint8_t*)vu->micro_mem, ((uint64_t)vu->micro_mem_size + 1) * sizeof(vu->micro_mem[0]) };
}

static Memory from_vu_mem(vu::Vu* vu) {
    if (!vu) {
        return {};
    }

    return { (uint8_t*)vu->vu_mem, ((uint64_t)vu->vu_mem_size + 1) * sizeof(vu->vu_mem[0]) };
}

static Memory locate(ps2::Ps2* ps2, uint32_t region) {
    switch (region) {
        case EE_RAM: return from_ram(ps2->ee_ram);
        case EE_SCRATCHPAD: return ps2->ee ? from_ram(ps2->ee->spr) : Memory {};
        case IOP_RAM: return from_ram(ps2->iop_ram);
        case IOP_SCRATCHPAD: return from_ram(ps2->iop_spr);
        case BIOS_ROM: return from_bios(ps2->bios);
        case SPU2_RAM: return ps2->spu2 ? Memory { (uint8_t*)ps2->spu2->ram, sizeof(ps2->spu2->ram) } : Memory {};
        case VU0_CODE: return from_micro_mem(ps2->vu0);
        case VU0_DATA: return from_vu_mem(ps2->vu0);
        case VU1_CODE: return from_micro_mem(ps2->vu1);
        case VU1_DATA: return from_vu_mem(ps2->vu1);
    }

    return {};
}

static uint64_t transfer_size(const Memory& memory, uint64_t address, uint64_t total) {
    const bool inside = memory.ptr && address < memory.size;

    if (!inside) {
        return 0;
    }

    return std::min(total, memory.size - address);
}

static void prepare_write(ps2::Ps2* ps2, uint32_t region) {
    const bool vu1 = region == VU1_CODE || region == VU1_DATA;

    if (vu1) {
        mtvu::sync(ps2->mtvu, mtvu::SYNC_VU1_MEMORY);
    }
}

static void finish_write(ps2::Ps2* ps2, uint32_t region, uint64_t address, uint64_t count) {
    const uint64_t last = address + count - 1;

    switch (region) {
        case EE_RAM: {
            for (uint64_t page = address / ee::MIN_PAGESIZE; page <= last / ee::MIN_PAGESIZE; page++) {
                ee::invalidate_block(ps2->ee, (uint32_t)(page * ee::MIN_PAGESIZE));
            }
        } break;

        case EE_SCRATCHPAD: {
            ee::invalidate_spr(ps2->ee);
        } break;

        case IOP_RAM: {
            for (uint64_t page = address / _IOP_CACHE_PAGESIZE; page <= last / _IOP_CACHE_PAGESIZE; page++) {
                iop::invalidate_block(ps2->iop, (uint32_t)(page * _IOP_CACHE_PAGESIZE));
            }
        } break;

        case VU0_CODE: {
            vu::invalidate_range(ps2->vu0, (uint32_t)address, (uint32_t)count);
        } break;

        case VU1_CODE: {
            vu::invalidate_range(ps2->vu1, (uint32_t)address, (uint32_t)count);
        } break;
    }
}

}

using namespace iris::mhsx;

uint64_t MHSX_EMU_CALL ReadEmulatedMemory(uint32_t region, uint64_t address, uint64_t total, void* dst) {
    Access access;

    const bool valid = access.ps2 && region < REGION_COUNT && dst;

    if (!valid) {
        return 0;
    }

    const Memory memory = locate(access.ps2, region);
    const uint64_t count = transfer_size(memory, address, total);

    if (!count) {
        return 0;
    }

    std::memcpy(dst, memory.ptr + address, count);

    return count;
}

uint64_t MHSX_EMU_CALL WriteEmulatedMemory(uint32_t region, uint64_t address, uint64_t total, const void* src) {
    Access access;

    const bool writable = access.ps2 && region < REGION_COUNT && src && (regions[region].flags & MHSX_EMF_WRITE);

    if (!writable) {
        return 0;
    }

    const Memory memory = locate(access.ps2, region);
    const uint64_t count = transfer_size(memory, address, total);

    if (!count) {
        return 0;
    }

    prepare_write(access.ps2, region);

    std::memcpy(memory.ptr + address, src, count);

    finish_write(access.ps2, region, address, count);

    return count;
}

uint32_t MHSX_EMU_CALL TotalMemoryRegions(void) {
    Access access;

    return access.ps2 ? REGION_COUNT : 0;
}

uint32_t MHSX_EMU_CALL GetEmulatedMemoryRange(uint32_t region, uint64_t* first, uint64_t* last) {
    Access access;

    const bool valid = access.ps2 && region < REGION_COUNT && first && last;

    if (!valid) {
        return 0;
    }

    const Memory memory = locate(access.ps2, region);

    if (!memory.ptr || !memory.size) {
        return 0;
    }

    *first = 0;
    *last = memory.size - 1;

    return 1;
}

const char* MHSX_EMU_CALL GetEmulatedMemoryRegionName(uint32_t region) {
    if (region >= REGION_COUNT) {
        return nullptr;
    }

    return regions[region].name;
}

uint32_t MHSX_EMU_CALL GetEmulatedMemoryRegionFlags(uint32_t region) {
    if (region >= REGION_COUNT) {
        return 0;
    }

    return regions[region].flags;
}

uint32_t MHSX_EMU_CALL GetEmulatedMemoryAddressUnitBits(uint32_t region) {
    if (region >= REGION_COUNT) {
        return 0;
    }

    return 8;
}

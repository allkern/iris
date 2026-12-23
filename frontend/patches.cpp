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

#include <cctype>
#include <cstdint>

#include "iris.hpp"
#include "patches.hpp"

#include "ps2.hpp"
#include "ee/bus.hpp"
#include "iop/disc.hpp"

namespace iris::patches {

struct Patch {
    const char* serial;
    uint32_t addr;
    uint32_t value;
};

static const Patch patch_db[] = {
    // Dead or Alive 2 (Japan/Europe/USA)
    // These games require cache emulation in order to work.
    // Here's a great post explaining how the games break and why the patches work:
    // https://www.freestepdodge.com/threads/sins-of-the-ps2-dead-or-alive-2-ps2-emulation-issue-discussion.8700/
    { "SLPS-25002", 0x00290408, 0x24060000 },
    { "SCES-50003", 0x002b4c44, 0x24060000 },
    { "SLUS-20071", 0x002b06ec, 0x24060000 },
};

struct Tweak {
    const char* serial;
    int emulate_mmu;
    int spu2_sync;
};

static const Tweak tweak_db[] = {
    // Linux (for PlayStation 2) Release 1.0 (Disc 1) (USA/Europe/Japan), PS2 Linux Beta Release 1 (Japan)
    // Requires MMU
    { "PBPX-95507", TWEAK_ENABLED, TWEAK_AUTO },
    { "PBPX-95509", TWEAK_ENABLED, TWEAK_AUTO },
    { "SCPS-17501", TWEAK_ENABLED, TWEAK_AUTO },
    { "PBPX-95501", TWEAK_ENABLED, TWEAK_AUTO },

    // Bouken Jidai Katsugeki: Goemon (Japan)
    // Requires MMU
    { "SLPM-65014", TWEAK_ENABLED, TWEAK_AUTO },
    { "SLPM-65066", TWEAK_ENABLED, TWEAK_AUTO },
    { "SLPM-65617", TWEAK_ENABLED, TWEAK_AUTO },

    // Ridge Racer V (USA/Europe/Japan)
    // Sync SPU2 required for some audio tracks
    { "SLUS-20002", TWEAK_AUTO, TWEAK_ENABLED },
    { "SCES-50000", TWEAK_AUTO, TWEAK_ENABLED },
    { "SLPS-20001", TWEAK_AUTO, TWEAK_ENABLED },
    { "SLPM-60109", TWEAK_AUTO, TWEAK_ENABLED },
    { "SLPS-71502", TWEAK_AUTO, TWEAK_ENABLED },

    // Ace Combat 04: Shattered Skies (USA/Japan), Ace Combat: Distant Thunder (Europe)
    // Sync SPU2 required for the intro and menu music
    { "SLUS-20152", TWEAK_AUTO, TWEAK_ENABLED },
    { "SCES-50410", TWEAK_AUTO, TWEAK_ENABLED },
    { "SLPS-25052", TWEAK_AUTO, TWEAK_ENABLED },
    { "SLPM-60149", TWEAK_AUTO, TWEAK_ENABLED },
    { "SLPS-73205", TWEAK_AUTO, TWEAK_ENABLED },
    { "SLPS-73410", TWEAK_AUTO, TWEAK_ENABLED },

    // Gran Turismo 4 (USA/Europe/Japan/Asia/Korea/China)
    // Sync SPU2 required for the intro FMV (verified on the USA version)
    // { "SCUS-97328", TWEAK_AUTO, TWEAK_ENABLED },
    // { "SCUS-97436", TWEAK_AUTO, TWEAK_ENABLED },
    // { "SCUS-97563", TWEAK_AUTO, TWEAK_ENABLED },
    // { "SCUS-90682", TWEAK_AUTO, TWEAK_ENABLED },
    // { "SCES-51719", TWEAK_AUTO, TWEAK_ENABLED },
    // { "SCPS-17001", TWEAK_AUTO, TWEAK_ENABLED },
    // { "SCPS-19252", TWEAK_AUTO, TWEAK_ENABLED },
    // { "PBPX-95601", TWEAK_AUTO, TWEAK_ENABLED },
    // { "SCAJ-30006", TWEAK_AUTO, TWEAK_ENABLED },
    // { "SCAJ-30007", TWEAK_AUTO, TWEAK_ENABLED },
    // { "SCAJ-30008", TWEAK_AUTO, TWEAK_ENABLED },
    // { "SCKA-30001", TWEAK_AUTO, TWEAK_ENABLED },
    // { "SCCS-60002", TWEAK_AUTO, TWEAK_ENABLED },

    // FlatOut 2 (USA/Europe/Korea), FlatOut 2 GTR (Japan)
    // Sync SPU2 required for the intro FMVs
    { "SLUS-21251", TWEAK_AUTO, TWEAK_ENABLED },
    { "SLES-54002", TWEAK_AUTO, TWEAK_ENABLED },
    { "SLES-54003", TWEAK_AUTO, TWEAK_ENABLED },
    { "SLKA-25401", TWEAK_AUTO, TWEAK_ENABLED },
    { "SLPM-66591", TWEAK_AUTO, TWEAK_ENABLED },
};

static bool resolve(int setting, int game, bool enable_tweaks, bool fallback) {
    if (setting != TWEAK_AUTO) {
        return setting == TWEAK_ENABLED;
    }

    if (enable_tweaks && game != TWEAK_AUTO) {
        return game == TWEAK_ENABLED;
    }

    return fallback;
}

bool resolve_mmu(Instance* iris, const SystemSettings& settings) {
    if (iris->ps2->detected_system == ps2::KOALA_STATION) {
        return true;
    }

    return resolve(settings.emulate_mmu, iris->tweaks.emulate_mmu, settings.enable_tweaks, false);
}

bool resolve_spu2_sync(Instance* iris, const SystemSettings& settings) {
    return resolve(settings.spu2_sync, iris->tweaks.spu2_sync, settings.enable_tweaks, false);
}

void sync_tweaks(Instance* iris) {
    ee::set_mmu(iris->ps2->ee, resolve_mmu(iris, iris->settings.system));
    spu2::set_sync(iris->ps2->spu2, resolve_spu2_sync(iris, iris->settings.system));
}

static void apply_tweaks(Instance* iris, const std::string& serial) {
    for (const Tweak& tweak : tweak_db) {
        if (serial != tweak.serial) {
            continue;
        }

        iris->tweaks.emulate_mmu = tweak.emulate_mmu;
        iris->tweaks.spu2_sync = tweak.spu2_sync;

        break;
    }

    sync_tweaks(iris);

    bool found = iris->tweaks.emulate_mmu != TWEAK_AUTO || iris->tweaks.spu2_sync != TWEAK_AUTO;

    if (!found || !iris->settings.system.enable_tweaks) {
        return;
    }

    iris_info(&iris->log.emu, "Using game-specific settings for {}", serial.c_str());

    push_info(iris, "Using game-specific settings for " + serial);
}

std::string get_serial(const char* boot_path) {
    std::string name = boot_path;

    size_t start = name.find_last_of("\\/:");

    if (start != std::string::npos) {
        name = name.substr(start + 1);
    }

    size_t end = name.find(';');

    if (end != std::string::npos) {
        name.resize(end);
    }

    std::string serial;

    for (char c : name) {
        if (c == '_') {
            serial += '-';
        } else if (c != '.' && !isspace((unsigned char)c)) {
            serial += (char)toupper((unsigned char)c);
        }
    }

    return serial;
}

void clear(Instance* iris) {
    ee::bus::clear_patches(iris->ps2->ee_bus);

    iris->tweaks = Tweaks();

    sync_tweaks(iris);
}

void apply(Instance* iris, const char* boot_path) {
    clear(iris);

    if (!boot_path) {
        return;
    }

    std::string serial = get_serial(boot_path);

    apply_tweaks(iris, serial);

    if (!iris->settings.system.enable_patches) {
        return;
    }

    int count = 0;

    for (const Patch& patch : patch_db) {
        if (serial != patch.serial) {
            continue;
        }

        ee::bus::set_patch(iris->ps2->ee_bus, patch.addr, patch.value);

        count++;
    }

    if (count) {
        iris_info(&iris->log.emu, "Applied {} patch(es) for {}", count, serial.c_str());

        std::string msg = "Applied " + std::to_string(count) + (count == 1 ? " patch for " : " patches for ") + serial;

        push_info(iris, msg);
    }
}

void reapply(Instance* iris) {
    if (!iris->ps2->cdvd->disc) {
        clear(iris);

        return;
    }

    apply(iris, iop::disc::get_boot_path(iris->ps2->cdvd->disc));
}

void insert(Instance* iris) {
    if (!iris->settings.system.apply_patches_on_insert) {
        return;
    }

    reapply(iris);
}

}

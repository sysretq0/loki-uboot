// SPDX-License-Identifier: GPL-3.0-or-later
/*
 * runtime/include/loki_rt/sec.hpp — Loki sec subsystem commands.
 *
 * Only sec. No hyp, init, pmsg, mmio, logs, collect, dtsmap.
 */
#pragma once

#include <cstdint>
#include <string>

#include "loki_rt/common.hpp"

namespace loki {

// Global options parsed by main.cpp, passed to the sec module.
struct RuntimeOpts {
    std::string dev;            // explicit `para` device, "" = auto-detect
    bool has_ring_phys = false;
    uint64_t ring_phys = kRingPhys;
    double cntfrq = kDefaultCntfrqHz;
};

// Dispatch `loki sec ...`. argv[0] is "sec". Returns a process
// exit code (0 success, 1 runtime error, 2 usage error).
int sec_main(int argc, char** argv, const RuntimeOpts& opts);

void print_sec_help();
void print_smc_help();

}  // namespace loki

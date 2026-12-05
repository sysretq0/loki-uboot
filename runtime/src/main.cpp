// SPDX-License-Identifier: GPL-3.0-or-later
/*
 * runtime/src/main.cpp — Loki runtime CLI entry point (sec only).
 *
 * Structure: `loki` prints the full help. `$1` is the firmware
 * name; the only subsystem in this fork is `sec`. `loki sec`
 * prints the sec subsystem help. `loki sec <cmd>` dispatches
 * to the sec module.
 *
 * This fork has sec only. Hyp, init, pmsg, mmio, logs, collect,
 * dtsmap, and the rest of old Loki are retired and not ported.
 */
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#include "loki_rt/common.hpp"
#include "loki_rt/sec.hpp"

namespace {

constexpr const char* kVersion = "1.0.0";

void print_top_help() {
    std::printf(
        "Loki v%s — Loki sec (EL3) runtime CLI\n"
        "\n"
        "Usage: loki [GLOBAL_OPTS] <command> [ARGS]\n"
        "\n"
        "Global options:\n"
        "  --dev <PATH>        Explicit `para` block device path\n"
        "  --ring-phys <ADDR>  SMC ring physical address (default: 0xBFF40000)\n"
        "  --cntfrq <HZ>       ARM generic timer frequency in Hz (default: 13000000)\n"
        "  -V, --version       Print version and exit\n"
        "  -h, --help          Show this help\n"
        "\n"
        "Commands:\n"
        "  sec                 Loki sec (EL3) subsystem (SMC tracer, config)\n"
        "\n"
        "Run `loki sec` for the sec subsystem help.\n",
        kVersion);
}

}  // namespace

int main(int argc, char** argv) {
    // Global options may appear before the command.
    std::string dev;
    bool has_ring_phys = false;
    uint64_t ring_phys = 0;
    double cntfrq = 13000000.0;
    int idx = 1;

    while (idx < argc) {
        std::string a = argv[idx];
        if (a == "-h" || a == "--help") {
            print_top_help();
            return 0;
        }
        if (a == "-V" || a == "--version") {
            std::printf("loki %s\n", kVersion);
            return 0;
        }
        if (a == "--dev" && idx + 1 < argc) {
            dev = argv[++idx];
            ++idx;
            continue;
        }
        if (a == "--ring-phys" && idx + 1 < argc) {
            const char* s = argv[++idx];
            char* end = nullptr;
            unsigned long long v = std::strtoull(s, &end, 0);
            if (end == s || *end != '\0') {
                std::fprintf(stderr, "[!] Bad --ring-phys value: %s\n", s);
                return 2;
            }
            has_ring_phys = true;
            ring_phys = static_cast<uint64_t>(v);
            ++idx;
            continue;
        }
        if (a == "--cntfrq" && idx + 1 < argc) {
            const char* s = argv[++idx];
            char* end = nullptr;
            double v = std::strtod(s, &end);
            if (end == s || *end != '\0' || v <= 0.0) {
                std::fprintf(stderr, "[!] Bad --cntfrq value: %s\n", s);
                return 2;
            }
            cntfrq = v;
            ++idx;
            continue;
        }
        break;
    }
    if (idx >= argc) {
        print_top_help();
        return 0;
    }

    std::string cmd = argv[idx];
    if (cmd == "sec") {
        loki::RuntimeOpts opts;
        opts.dev = dev;
        opts.has_ring_phys = has_ring_phys;
        opts.ring_phys = has_ring_phys ? ring_phys : loki::kRingPhys;
        opts.cntfrq = cntfrq;
        return loki::sec_main(argc - idx - 1, argv + idx + 1, opts);
    }

    std::fprintf(stderr, "[!] Unknown command: %s\n\n", cmd.c_str());
    print_top_help();
    return 2;
}

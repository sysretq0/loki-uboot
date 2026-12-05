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

void print_sec_help() {
    std::printf(
        "Usage: loki sec <command> [ARGS]\n"
        "\n"
        "Loki sec (EL3) subsystem — SMC tracer status, persistent\n"
        "config, and SMC ring dumps.\n"
        "\n"
        "Commands:\n"
        "  status              Show hook state, tracing state, ring counts,\n"
        "                      and persistent config\n"
        "  config show         Show the persistent sec config in `para`\n"
        "  config on           Enable sec persistently (writes `para`)\n"
        "  config off          Disable sec persistently (writes `para`)\n"
        "  smc dump [secure|normal] [--tail N] [--all] [--follow|-f]\n"
        "                      Dump the SMC ring: early ring (all records)\n"
        "                      then the continuous ring (last N, default 16).\n"
        "                      secure = normal-world flag clear only;\n"
        "                      normal = normal-world flag set only.\n"
        "                      --follow streams new records until Ctrl+C.\n"
        "  smc dump --file <PATH> [--tail N] [--all] [secure|normal]\n"
        "                      Dump a saved ring file instead of /dev/mem\n"
        "  smc save <FILE>     Save the live ring (both rings, 512 KiB)\n"
        "                      to a file, for reading on Android without\n"
        "                      /dev/mem\n"
        "\n"
        "Global options (before the command): --dev, --ring-phys, --cntfrq.\n"
        "\n"
        "Notes:\n"
        "  - The ring is 512 KiB at 0xBFF40000: 64 KiB early (frozen)\n"
        "    + 448 KiB continuous (circular). Each record is 64 bytes.\n"
        "  - Sec tracing is for timing: when SMCs happen, in what order.\n"
        "  - Android has no /dev/mem. Save the ring on mainline first\n"
        "    (`loki sec smc save`), copy the file to Android, then\n"
        "    `loki sec smc dump --file <PATH>`.\n");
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
    (void)dev;
    (void)has_ring_phys;
    (void)ring_phys;
    (void)cntfrq;

    if (idx >= argc) {
        print_top_help();
        return 0;
    }

    std::string cmd = argv[idx];
    if (cmd == "sec") {
        if (idx + 1 >= argc) {
            print_sec_help();
            return 0;
        }
        std::fprintf(stderr, "[!] sec subcommands are not implemented yet\n");
        print_sec_help();
        return 1;
    }

    std::fprintf(stderr, "[!] Unknown command: %s\n\n", cmd.c_str());
    print_top_help();
    return 2;
}

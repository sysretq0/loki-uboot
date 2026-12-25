// SPDX-License-Identifier: GPL-3.0-or-later
/*
 * runtime/src/sec.cpp — Loki sec subsystem commands.
 *
 *   loki sec status
 *   loki sec config show|on|off
 *   loki sec smc dump [secure|normal|all] [--tail N] [--all]
 *                      [--follow|-f] [--verify] [--file PATH]
 *   loki sec smc save <FILE>
 *
 * Sec tracing is for timing: when SMCs happen, in what order.
 * The ring is 512 KiB at 0xBFF40000: 64 KiB early (frozen, holds
 * the firmware loading SMCs) + 448 KiB continuous (circular).
 * Each record is 112 bytes (v4): cntpct, FID/CPU/flags, a1..a4,
 * r0..r3, ELR_EL3, SPSR_EL3, seq, boot_id and CRC32.
 * The NS flag (bit 2) differentiates normal world (1) from secure world (0).
 *
 * Output format matches the U-Boot `sec ring` command, so a
 * ring dumped here lines up with one dumped in U-Boot.
 *
 * Android has no /dev/mem. read_dram_region falls back to
 * /proc/atf_log/raw_dump_all, which exposes the atf-log-reserved
 * region containing the ring; --file still works for saved rings.
 * Userspace cannot issue SMCs, so "tracing on/off" is inferred:
 * status reads write_seq twice; if it advances, the hook is
 * logging. Hook presence means a valid ring header in DRAM.
 */
#include "loki_rt/sec.hpp"
#include "loki_rt/smc_names.hpp"

#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cerrno>
#include <map>
#include <tuple>
#include <unistd.h>
#include <vector>

namespace loki {
namespace {

volatile std::sig_atomic_t g_stop = 0;

void on_signal(int) { g_stop = 1; }

// Default filter: skip noisy LPM, DCM, WDT and PSCI SMCs. Must match
// the U-Boot sec client default.
constexpr uint32_t kFilterDefault = (1U << 0) | (1U << 1) | (1U << 2) | (1U << 3);

enum WorldFilter { kWorldAll = 0, kWorldSecure = 1, kWorldNormal = 2 };

struct RingHeader {
    uint32_t magic = 0;
    uint32_t version = 0;
    uint32_t capacity = 0;
    uint32_t rec_size = 0;
    uint64_t boot_cntpct = 0;
    uint32_t boot_id = 0;
    uint32_t build_hash = 0;
    uint32_t hdr_crc = 0;
    uint32_t ext_magic = 0;
    uint32_t ext_info = 0;
    uint32_t hyp_present = 0;
    uint32_t hyp_version = 0;
    uint32_t hyp_heartbeat = 0;
    uint64_t write_seq = 0;
    uint32_t filter_mask = 0;
    uint32_t flags = 0;
    uint64_t hyp_slot_pa = 0;
    bool hdr_crc_ok = false;

    bool valid(uint32_t max_capacity) const {
        return hdr_crc_ok &&
               magic == LOKI_EL3_RING_MAGIC &&
               version == LOKI_EL3_RING_VERSION &&
               rec_size == LOKI_EL3_RING_REC_SIZE &&
               capacity >= 1U && capacity <= max_capacity;
    }
    bool has_stage2() const {
        return ext_magic == LOKI_EL3_EXT_MAGIC;
    }
    bool stage2_no_reset() const {
        return (ext_info & LOKI_EL3_RING_EXT_NO_RESET) != 0U;
    }
    uint32_t stage2_version() const {
        return ext_info >> LOKI_EL3_RING_EXT_VERSION_SHIFT;
    }
    bool damaged() const {
        return (flags & LOKI_EL3_RING_FLAG_DAMAGED) != 0U;
    }
};

struct SmcRecord {
    uint64_t seq = 0;
    uint64_t cntpct = 0;
    uint32_t fid = 0;
    uint16_t cpu = 0;
    uint16_t flags = 0;
    uint64_t a1 = 0;
    uint64_t a2 = 0;
    uint64_t a3 = 0;
    uint64_t a4 = 0;
    uint64_t r0 = 0;
    uint64_t r1 = 0;
    uint64_t r2 = 0;
    uint64_t r3 = 0;
    uint64_t elr = 0;
    uint64_t spsr = 0;
    uint32_t boot_id = 0;
    uint32_t crc32 = 0;
    bool crc_ok = false;

    bool is_normal_world() const {
        return (flags & LOKI_SMC_FLAG_NORMAL_WORLD) != 0U;
    }
    bool is_early() const {
        return (flags & LOKI_SMC_FLAG_EARLY) != 0U;
    }
    bool is_pre_call() const {
        return (flags & LOKI_SMC_FLAG_PRE_CALL) != 0U;
    }
    bool is_synthetic() const {
        return (flags & LOKI_SMC_FLAG_SYNTHETIC) != 0U;
    }
    bool is_marker() const {
        return (flags & LOKI_SMC_FLAG_MARKER) != 0U;
    }
    bool untouched(unsigned idx) const {
        return (flags & (1U << (8U + idx))) != 0U;
    }
    uint32_t untouched_mask() const {
        return static_cast<uint32_t>(
            (flags & LOKI_SMC_FLAG_RET_UNTOUCHED_MASK) >> 8);
    }
};

RingHeader parse_ring_header(const uint8_t* buf, size_t len) {
    RingHeader h;
    if (len < LOKI_EL3_RING_HDR_SIZE) return h;
    h.magic = rd_le32(buf + 0);
    h.version = rd_le32(buf + 4);
    h.capacity = rd_le32(buf + 8);
    h.rec_size = rd_le32(buf + 12);
    h.boot_cntpct = rd_le64(buf + 16);
    h.boot_id = rd_le32(buf + 24);
    h.build_hash = rd_le32(buf + 28);
    h.hdr_crc = rd_le32(buf + 32);
    h.ext_magic = rd_le32(buf + 36);
    h.ext_info = rd_le32(buf + 40);
    h.hyp_present = rd_le32(buf + 44);
    h.hyp_version = rd_le32(buf + 48);
    h.hyp_heartbeat = rd_le32(buf + 52);
    h.write_seq = rd_le64(buf + 56);
    h.filter_mask = rd_le32(buf + 64);
    h.flags = rd_le32(buf + 68);
    h.hyp_slot_pa = rd_le64(buf + 72);
    h.hdr_crc_ok = (crc32_ieee(buf, LOKI_EL3_HDR_CRC_LEN) == h.hdr_crc);
    return h;
}

// Read one record at ring-relative byte offset `off`
// (offset includes the 128-byte header). Returns false if the
// offset is out of range.
bool read_record(const std::vector<uint8_t>& buf, uint64_t off,
                 SmcRecord& rec) {
    if (off + LOKI_EL3_RING_REC_SIZE > buf.size()) return false;
    const uint8_t* p = buf.data() + off;
    rec.cntpct = rd_le64(p + 0);
    rec.fid = rd_le32(p + 8);
    rec.cpu = rd_le16(p + 12);
    rec.flags = rd_le16(p + 14);
    rec.a1 = rd_le64(p + 16);
    rec.a2 = rd_le64(p + 24);
    rec.a3 = rd_le64(p + 32);
    rec.a4 = rd_le64(p + 40);
    rec.r0 = rd_le64(p + 48);
    rec.r1 = rd_le64(p + 56);
    rec.r2 = rd_le64(p + 64);
    rec.r3 = rd_le64(p + 72);
    rec.elr = rd_le64(p + 80);
    rec.spsr = rd_le64(p + 88);
    rec.seq = rd_le64(p + 96);
    rec.boot_id = rd_le32(p + 104);
    rec.crc32 = rd_le32(p + 108);
    rec.crc_ok = (crc32_ieee(p, LOKI_EL3_REC_CRC_LEN) == rec.crc32);
    return true;
}

bool record_matches(const SmcRecord& rec, WorldFilter filter) {
    if (filter == kWorldAll) return true;
    if (filter == kWorldNormal) return rec.is_normal_world();
    return !rec.is_normal_world();  // secure
}

void print_record_compact(uint64_t seq, const SmcRecord& rec) {
    const char* ns = rec.is_normal_world() ? "N" : "S";
    const char* early = rec.is_early() ? "E" : " ";
    if (rec.is_marker()) {
        std::printf("%5llu %12llu %08x %s%s cpu%u a1=%016llx MARK "
                    "source=%llu payload=0x%08x %s\n",
                    static_cast<unsigned long long>(seq),
                    static_cast<unsigned long long>(rec.cntpct),
                    rec.fid, ns, early, static_cast<unsigned>(rec.cpu),
                    static_cast<unsigned long long>(rec.a1),
                    static_cast<unsigned long long>(rec.a1 & 0xFFFFFFFFULL),
                    static_cast<unsigned>(rec.a2 & 0xFFFFFFFFU),
                    decode_smc_name(rec.fid).c_str());
        return;
    }
    if (rec.is_synthetic()) {
        std::printf("%5llu %12llu %08x %s%s cpu%u a1=%016llx synth repeats=%llu total=%llu %s\n",
                    static_cast<unsigned long long>(seq),
                    static_cast<unsigned long long>(rec.cntpct),
                    rec.fid, ns, early, static_cast<unsigned>(rec.cpu),
                    static_cast<unsigned long long>(rec.a1),
                    static_cast<unsigned long long>(rec.a2),
                    static_cast<unsigned long long>(rec.a3),
                    decode_smc_name(rec.fid).c_str());
        return;
    }
    std::printf("%5llu %12llu %08x %s%s cpu%u a1=%016llx r0=%016llx %s\n",
                static_cast<unsigned long long>(seq),
                static_cast<unsigned long long>(rec.cntpct),
                rec.fid, ns, early, static_cast<unsigned>(rec.cpu),
                static_cast<unsigned long long>(rec.a1),
                static_cast<unsigned long long>(rec.r0),
                decode_smc_name(rec.fid).c_str());
}

void print_record_full(uint64_t seq, const SmcRecord& rec) {
    std::printf(
        "seq=%llu cntpct=%llu fid=0x%08x svc=%s name=%s ns=%s early=%u "
        "cpu=%u flags=0x%04x pre=%u a1=0x%016llx a2=0x%016llx "
        "a3=0x%016llx a4=0x%016llx r0=0x%016llx r1=0x%016llx "
        "r2=0x%016llx r3=0x%016llx untouched=0x%x synthetic=%u "
        "elr=0x%016llx spsr=0x%016llx\n",
        static_cast<unsigned long long>(seq),
        static_cast<unsigned long long>(rec.cntpct),
        rec.fid, smc_svc_name(rec.fid), decode_smc_name(rec.fid).c_str(),
        rec.is_normal_world() ? "N" : "S", rec.is_early() ? 1U : 0U,
        static_cast<unsigned>(rec.cpu), rec.flags, rec.is_pre_call() ? 1U : 0U,
        static_cast<unsigned long long>(rec.a1),
        static_cast<unsigned long long>(rec.a2),
        static_cast<unsigned long long>(rec.a3),
        static_cast<unsigned long long>(rec.a4),
        static_cast<unsigned long long>(rec.r0),
        static_cast<unsigned long long>(rec.r1),
        static_cast<unsigned long long>(rec.r2),
        static_cast<unsigned long long>(rec.r3),
        static_cast<unsigned>(rec.untouched_mask()),
        rec.is_synthetic() ? 1U : 0U,
        static_cast<unsigned long long>(rec.elr),
        static_cast<unsigned long long>(rec.spsr));
}

void print_record(uint64_t seq, const SmcRecord& rec, bool full) {
    if (full)
        print_record_full(seq, rec);
    else
        print_record_compact(seq, rec);
}

void print_record_header() {
    std::printf("seq      cntpct       fid      NS  cpu  a1                 r0                 name\n");
}

void print_summary(const char* ring_name, const std::vector<SmcRecord>& recs) {
    using VariantKey = std::tuple<uint64_t, uint64_t, uint64_t,
                                  uint64_t, uint64_t, uint64_t,
                                  uint64_t, uint16_t>;
    struct Group {
        uint64_t total = 0;
        std::map<VariantKey, uint64_t> variants;
    };
    std::map<std::pair<uint32_t, uint64_t>, Group> groups;
    for (const SmcRecord& r : recs) {
        auto& g = groups[{r.fid, r.a1}];
        g.total++;
        VariantKey k{r.a2, r.a3, r.a4, r.r0, r.r1, r.r2, r.r3, r.flags};
        g.variants[k]++;
    }
    std::printf("sec: %s summary (%zu records, %zu groups):\n",
                ring_name, recs.size(), groups.size());
    for (const auto& kv : groups) {
        const uint32_t fid = kv.first.first;
        const uint64_t a1 = kv.first.second;
        const Group& g = kv.second;
        std::printf("fid=0x%08x name=%s a1=0x%016llx total=%llu variants=%zu\n",
                    fid, decode_smc_name(fid).c_str(),
                    static_cast<unsigned long long>(a1),
                    static_cast<unsigned long long>(g.total),
                    g.variants.size());
        for (const auto& vk : g.variants) {
            const VariantKey& k = vk.first;
            const uint16_t flags = std::get<7>(k);
            const uint32_t untouched =
                (flags & LOKI_SMC_FLAG_RET_UNTOUCHED_MASK) >> 8;
            std::printf(
                "  n=%llu a2=0x%016llx a3=0x%016llx a4=0x%016llx "
                "r0=0x%016llx r1=0x%016llx r2=0x%016llx r3=0x%016llx "
                "untouched=0x%x flags=0x%04x\n",
                static_cast<unsigned long long>(vk.second),
                static_cast<unsigned long long>(std::get<0>(k)),
                static_cast<unsigned long long>(std::get<1>(k)),
                static_cast<unsigned long long>(std::get<2>(k)),
                static_cast<unsigned long long>(std::get<3>(k)),
                static_cast<unsigned long long>(std::get<4>(k)),
                static_cast<unsigned long long>(std::get<5>(k)),
                static_cast<unsigned long long>(std::get<6>(k)),
                untouched, flags);
        }
    }
}

// Load the full 512 KiB ring from /dev/mem or from a file.
// Returns false on error, with err set.
bool load_ring(const RuntimeOpts& opts, const std::string& file,
               std::vector<uint8_t>& buf, std::string& err) {
    if (!file.empty())
        return read_file_bytes(file, buf, err);
    if (!read_dram_region(opts.ring_phys, kRingSize, buf, err))
        return false;
    if (buf.size() != kRingSize) {
        err = "Short read of SMC ring: got " + std::to_string(buf.size()) +
              " bytes, expected " + std::to_string(kRingSize);
        return false;
    }
    return true;
}

// Collect the records of one ring (early or continuous) that match
// the filter, in seq order. If tail >= 0, keep only the last `tail`
// matching records. Returns false if the ring header is invalid.
bool collect_ring(const std::vector<uint8_t>& buf, uint32_t base_off,
                  uint32_t capacity, int64_t tail, WorldFilter filter,
                  std::vector<SmcRecord>& out, uint64_t& write_seq_out,
                  std::string& err) {
    out.clear();
    if (base_off + LOKI_EL3_RING_HDR_SIZE > buf.size()) {
        err = "Ring offset out of range";
        return false;
    }
    RingHeader hdr = parse_ring_header(buf.data() + base_off,
                                       buf.size() - base_off);
    write_seq_out = hdr.write_seq;
    if (!hdr.valid(capacity)) {
        char mbuf[16];
        std::snprintf(mbuf, sizeof(mbuf), "0x%08x", hdr.magic);
        err = std::string("Invalid ring header (magic=") + mbuf +
              ", version=" + std::to_string(hdr.version) +
              ", capacity=" + std::to_string(hdr.capacity) +
              ", rec_size=" + std::to_string(hdr.rec_size) + ")";
        return false;
    }
    uint64_t total = hdr.write_seq;
    uint64_t count = total < capacity ? total : capacity;
    uint64_t start_seq = total - count;
    // First pass: collect matching seqs (newest-first scan when
    // tailing, so we only read as many records as needed).
    if (tail >= 0) {
        std::vector<uint64_t> seqs;
        for (uint64_t seq = total; seq > start_seq; seq--) {
            uint64_t slot = (seq - 1) % capacity;
            uint64_t off = base_off + LOKI_EL3_RING_HDR_SIZE +
                           slot * LOKI_EL3_RING_REC_SIZE;
            SmcRecord rec;
            if (!read_record(buf, off, rec)) break;
            if (!rec.crc_ok || rec.seq != seq - 1 ||
                rec.boot_id != hdr.boot_id) continue;
            if (!record_matches(rec, filter)) continue;
            seqs.push_back(seq - 1);
            if (static_cast<int64_t>(seqs.size()) >= tail) break;
        }
        // Print oldest-first: re-read in forward order.
        for (auto it = seqs.rbegin(); it != seqs.rend(); ++it) {
            uint64_t slot = *it % capacity;
            uint64_t off = base_off + LOKI_EL3_RING_HDR_SIZE +
                           slot * LOKI_EL3_RING_REC_SIZE;
            SmcRecord rec;
            if (!read_record(buf, off, rec)) break;
            if (!rec.crc_ok || rec.seq != *it ||
                rec.boot_id != hdr.boot_id) continue;
            out.push_back(rec);
        }
        return true;
    }
    for (uint64_t seq = start_seq; seq < total; ++seq) {
        uint64_t slot = seq % capacity;
        uint64_t off = base_off + LOKI_EL3_RING_HDR_SIZE +
                       slot * LOKI_EL3_RING_REC_SIZE;
        SmcRecord rec;
        if (!read_record(buf, off, rec)) break;
        if (!rec.crc_ok || rec.seq != seq ||
            rec.boot_id != hdr.boot_id) continue;
        if (!record_matches(rec, filter)) continue;
        out.push_back(rec);
    }
    return true;
}

int cmd_status(const RuntimeOpts& opts) {
    std::vector<uint8_t> buf;
    std::string err;
    std::printf("loki sec:\n");
    if (!load_ring(opts, "", buf, err)) {
        std::printf("  ring: unreadable (%s)\n", err.c_str());
    } else {
        RingHeader early =
            parse_ring_header(buf.data(), buf.size());
        RingHeader cont = parse_ring_header(buf.data() + kContOff,
                                            buf.size() - kContOff);
        bool hook = early.valid(kEarlyCapacity) ||
                    cont.valid(kContCapacity);
        std::printf("  hook present: %s\n", hook ? "yes (ring header valid)"
                                                 : "no");
        if (early.valid(kEarlyCapacity)) {
            std::printf("  early ring: valid | seq=%llu cap=%u filter=0x%x boot=0x%08x\n",
                        static_cast<unsigned long long>(early.write_seq),
                        early.capacity, early.filter_mask, early.boot_id);
        } else {
            std::printf("  early ring: empty/inactive (magic=0x%08x hdr_crc=%s)\n",
                        early.magic, early.hdr_crc_ok ? "ok" : "bad");
        }
        if (cont.valid(kContCapacity)) {
            std::printf("  continuous ring: valid | seq=%llu cap=%u filter=0x%x boot=0x%08x\n",
                        static_cast<unsigned long long>(cont.write_seq),
                        cont.capacity, cont.filter_mask, cont.boot_id);
            // Tracing on/off is not visible from userspace (no SMC).
            // Read write_seq twice; if it advances, the hook logs.
            ::usleep(200000);
            std::vector<uint8_t> buf2;
            if (load_ring(opts, "", buf2, err)) {
                RingHeader cont2 = parse_ring_header(
                    buf2.data() + kContOff, buf2.size() - kContOff);
                if (cont2.valid(kContCapacity)) {
                    std::printf("  tracing: %s (write_seq %llu -> %llu)\n",
                                cont2.write_seq > cont.write_seq
                                    ? "on"
                                    : "off / idle",
                                static_cast<unsigned long long>(cont.write_seq),
                                static_cast<unsigned long long>(cont2.write_seq));
                }
            }
        } else {
            std::printf("  continuous ring: empty/inactive (magic=0x%08x hdr_crc=%s)\n",
                        cont.magic, cont.hdr_crc_ok ? "ok" : "bad");
        }
        bool s2 = early.has_stage2() || cont.has_stage2();
        if (s2) {
            const RingHeader& h = early.has_stage2() ? early : cont;
            std::printf("  stage-2: attached=%s no-reset=%s version=0x%x\n",
                        "yes", h.stage2_no_reset() ? "yes" : "no",
                        h.stage2_version());
        } else {
            std::printf("  stage-2: not attached (no header metadata)\n");
        }
        const RingHeader& hh = early.hyp_present ? early : cont;
        if (hh.hyp_present) {
            std::printf("  hyp: present=%u version=0x%x heartbeat=%u slot_pa=0x%llx\n",
                        hh.hyp_present, hh.hyp_version, hh.hyp_heartbeat,
                        static_cast<unsigned long long>(hh.hyp_slot_pa));
        } else {
            std::printf("  hyp: not present (EL2 native path)\n");
        }
    }

    std::string dev;
    if (!find_para_dev(opts.dev, dev, err)) {
        std::printf("  persistent config: unavailable (%s)\n", err.c_str());
        return 0;
    }
    std::vector<uint8_t> raw;
    if (!read_para_slice(dev, kSecCfgOff, 24, raw, err)) {
        std::printf("  persistent config: unreadable (%s)\n", err.c_str());
        return 0;
    }
    SecCfg cfg = parse_sec_cfg(raw.data(), raw.size());
    if (!cfg.valid) {
        std::printf("  persistent config: none (sec off)\n");
    } else {
        std::printf("  persistent config: enabled=%u filter=0x%x (%s)\n",
                    cfg.enabled, cfg.filter_mask, dev.c_str());
    }
    return 0;
}

int cmd_config_show(const RuntimeOpts& opts) {
    std::string dev, err;
    if (!find_para_dev(opts.dev, dev, err)) {
        std::fprintf(stderr, "[!] %s\n", err.c_str());
        return 1;
    }
    std::vector<uint8_t> raw;
    if (!read_para_slice(dev, kSecCfgOff, 24, raw, err)) {
        std::fprintf(stderr, "[!] %s\n", err.c_str());
        return 1;
    }
    SecCfg cfg = parse_sec_cfg(raw.data(), raw.size());
    if (!cfg.valid) {
        std::printf("[*] %s @ 0x%llx: empty / disabled\n",
                    dev.c_str(),
                    static_cast<unsigned long long>(kSecCfgOff));
        return 0;
    }
    std::printf("[+] %s @ 0x%llx: magic=LKE3 version=%u enabled=%u "
                "filter=0x%x flags=0x%x crc32=0x%08x (valid)\n",
                dev.c_str(),
                static_cast<unsigned long long>(kSecCfgOff),
                cfg.version, cfg.enabled, cfg.filter_mask, cfg.flags,
                cfg.crc32);
    return 0;
}

int cmd_config_set(const RuntimeOpts& opts, uint32_t enabled) {
    std::string dev, err;
    if (!find_para_dev(opts.dev, dev, err)) {
        std::fprintf(stderr, "[!] %s\n", err.c_str());
        return 1;
    }
    // Preserve the existing filter mask when one is set.
    uint32_t filter = kFilterDefault;
    std::vector<uint8_t> raw;
    if (read_para_slice(dev, kSecCfgOff, 24, raw, err)) {
        SecCfg cur = parse_sec_cfg(raw.data(), raw.size());
        if (cur.valid) filter = cur.filter_mask;
    }
    std::vector<uint8_t> blob = encode_sec_cfg(enabled, filter, 0);
    if (!write_para_slice(dev, kSecCfgOff, blob.data(), blob.size(), err)) {
        std::fprintf(stderr, "[!] %s\n", err.c_str());
        return 1;
    }
    // Read back and verify.
    std::vector<uint8_t> rb;
    if (!read_para_slice(dev, kSecCfgOff, 24, rb, err)) {
        std::fprintf(stderr, "[!] Read-back failed: %s\n", err.c_str());
        return 1;
    }
    SecCfg verify = parse_sec_cfg(rb.data(), rb.size());
    if (!verify.valid || verify.enabled != enabled) {
        std::fprintf(stderr, "[!] Read-back verification failed!\n");
        return 1;
    }
    std::printf("[+] Wrote `para` config: enabled=%u filter=0x%x "
                "crc32=0x%08x (takes effect on next boot)\n",
                enabled, filter, verify.crc32);
    return 0;
}

bool parse_u32_arg(const std::string& s, uint32_t& out) {
    if (s.empty()) return false;
    errno = 0;
    char* end = nullptr;
    unsigned long v = std::strtoul(s.c_str(), &end, 0);
    if (errno != 0 || end == s.c_str() || *end != '\0' || v > 0xffffffffUL)
        return false;
    out = static_cast<uint32_t>(v);
    return true;
}

int cmd_config_set_filter(const RuntimeOpts& opts, uint32_t mask) {
    std::string dev, err;
    if (!find_para_dev(opts.dev, dev, err)) {
        std::fprintf(stderr, "[!] %s\n", err.c_str());
        return 1;
    }
    uint32_t enabled = 1;
    std::vector<uint8_t> raw;
    if (read_para_slice(dev, kSecCfgOff, 24, raw, err)) {
        SecCfg cur = parse_sec_cfg(raw.data(), raw.size());
        (void)cur;
    }
    std::vector<uint8_t> blob = encode_sec_cfg(enabled, mask, 0);
    if (!write_para_slice(dev, kSecCfgOff, blob.data(), blob.size(), err)) {
        std::fprintf(stderr, "[!] %s\n", err.c_str());
        return 1;
    }
    std::vector<uint8_t> rb;
    if (!read_para_slice(dev, kSecCfgOff, 24, rb, err)) {
        std::fprintf(stderr, "[!] Read-back failed: %s\n", err.c_str());
        return 1;
    }
    SecCfg verify = parse_sec_cfg(rb.data(), rb.size());
    if (!verify.valid || verify.filter_mask != mask) {
        std::fprintf(stderr, "[!] Read-back verification failed!\n");
        return 1;
    }
    std::printf("[+] Wrote `para` config: enabled=%u filter=0x%x "
                "crc32=0x%08x (takes effect on next boot)\n",
                enabled, mask, verify.crc32);
    return 0;
}

struct DumpOpts {
    std::string file;
    WorldFilter filter = kWorldAll;
    int64_t tail = 16;
    bool all = false;
    bool follow = false;
    bool full = false;
    bool summary = false;
    bool tail_explicit = false;
    bool coverage = false;
    bool verify = false;
};

int do_coverage(const RuntimeOpts& opts, const DumpOpts& dopts)
{
    std::vector<uint8_t> buf;
    std::string err;
    if (!load_ring(opts, dopts.file, buf, err)) {
        std::fprintf(stderr, "[!] %s\n", err.c_str());
        return 1;
    }
    std::vector<SmcRecord> early, cont;
    uint64_t early_seq = 0, cont_seq = 0;
    if (!collect_ring(buf, 0, kEarlyCapacity, -1, kWorldAll, early, early_seq,
                      err)) {
        std::fprintf(stderr, "[!] Early ring: %s\n", err.c_str());
        return 1;
    }
    if (!collect_ring(buf, kContOff, kContCapacity, -1, kWorldAll, cont,
                      cont_seq, err)) {
        std::fprintf(stderr, "[!] Continuous ring: %s\n", err.c_str());
        return 1;
    }
    struct Cov {
        uint64_t count = 0;
        uint64_t first_seq = 0;
        bool first_early = true;
    };
    std::map<uint32_t, Cov> cov;
    auto add = [&](const std::vector<SmcRecord>& rs, bool is_early) {
        for (const SmcRecord& r : rs) {
            auto it = cov.find(r.fid);
            if (it == cov.end()) {
                Cov c;
                c.count = 1;
                c.first_seq = r.seq;
                c.first_early = is_early;
                cov.emplace(r.fid, c);
            } else {
                it->second.count++;
            }
        }
    };
    add(early, true);
    // The early ring is a frozen prefix of the event stream. While the
    // continuous ring has not wrapped, its first early_seq records are the
    // same events and must not be double-counted.
    std::vector<SmcRecord> cont_unique;
    for (const SmcRecord& r : cont) {
        if (cont_seq <= kContCapacity && r.seq < early_seq)
            continue;
        cont_unique.push_back(r);
    }
    add(cont_unique, false);
    std::printf("sec: coverage (early+continuous, %zu distinct FIDs):\n",
                cov.size());
    size_t unknown = 0;
    for (const auto& kv : cov) {
        const uint32_t fid = kv.first;
        const Cov& c = kv.second;
        const std::string name = decode_smc_name(fid);
        const bool known = name.rfind("SMC_0x", 0) != 0 &&
                           name.rfind("TOS_FAST_0x", 0) != 0 &&
                           name.rfind("TOS_YIELD_0x", 0) != 0;
        if (!known) unknown++;
        std::printf("fid=0x%08x name=%-45s known=%u count=%llu first=%s:%llu\n",
                    fid, name.c_str(), known ? 1U : 0U,
                    static_cast<unsigned long long>(c.count),
                    c.first_early ? "early" : "cont",
                    static_cast<unsigned long long>(c.first_seq));
    }
    std::printf("sec: coverage unknown FIDs: %zu\n", unknown);
    return 0;
}

void print_ring_records(const char* name, const std::vector<SmcRecord>& recs,
                        const DumpOpts& dopts, bool early) {
    if (dopts.summary) {
        print_summary(name, recs);
        return;
    }
    if (early)
        std::printf("sec: early ring (%zu records):\n", recs.size());
    else
        std::printf("sec: continuous ring (last %zu records):\n", recs.size());
    if (!dopts.full) print_record_header();
    for (const SmcRecord& r : recs) print_record(r.seq, r, dopts.full);
}

int do_dump_once(const RuntimeOpts& opts, const DumpOpts& dopts) {
    std::vector<uint8_t> buf;
    std::string err;
    if (!load_ring(opts, dopts.file, buf, err)) {
        std::fprintf(stderr, "[!] %s\n", err.c_str());
        return 1;
    }
    // Early ring first: all records. It holds the firmware
    // loading SMCs and is frozen, so it is small.
    std::vector<SmcRecord> recs;
    uint64_t seq = 0;
    if (!collect_ring(buf, 0, kEarlyCapacity, -1, dopts.filter, recs,
                      seq, err)) {
        std::fprintf(stderr, "[!] Early ring: %s\n", err.c_str());
        return 1;
    }
    print_ring_records("early", recs, dopts, true);

    // Continuous ring: last N (or all with --all).
    int64_t tail = dopts.all ? -1 : dopts.tail;
    recs.clear();
    if (!collect_ring(buf, kContOff, kContCapacity, tail, dopts.filter,
                      recs, seq, err)) {
        std::fprintf(stderr, "[!] Continuous ring: %s\n", err.c_str());
        return 1;
    }
    print_ring_records("continuous", recs, dopts, false);
    return 0;
}

int do_dump_follow(const RuntimeOpts& opts, const DumpOpts& dopts) {
    if (dopts.summary || dopts.coverage) {
        std::fprintf(stderr, "[!] --summary/--coverage cannot be combined with --follow\n");
        return 2;
    }
    if (!dopts.file.empty()) {
        std::fprintf(stderr,
                     "[!] --follow needs a live ring; it does not work "
                     "with --file\n");
        return 2;
    }
    std::signal(SIGINT, on_signal);
    std::signal(SIGTERM, on_signal);

    // Print what is already there, then stream new records.
    if (do_dump_once(opts, dopts) != 0) return 1;

    // Track the last seq printed per ring.
    uint64_t last_early = 0, last_cont = 0;
    {
        std::vector<uint8_t> buf;
        std::string err;
        if (load_ring(opts, "", buf, err)) {
            RingHeader e = parse_ring_header(buf.data(), buf.size());
            RingHeader c = parse_ring_header(buf.data() + kContOff,
                                             buf.size() - kContOff);
            if (e.valid(kEarlyCapacity)) last_early = e.write_seq;
            if (c.valid(kContCapacity)) last_cont = c.write_seq;
        }
    }
    std::printf("sec: following (Ctrl+C to stop)...\n");
    while (!g_stop) {
        ::usleep(200000);
        std::vector<uint8_t> buf;
        std::string err;
        if (!load_ring(opts, "", buf, err)) continue;
        RingHeader e = parse_ring_header(buf.data(), buf.size());
        RingHeader c = parse_ring_header(buf.data() + kContOff,
                                         buf.size() - kContOff);
        // Early ring: frozen, but print anything new anyway.
        if (e.valid(kEarlyCapacity) && e.write_seq > last_early) {
            std::vector<SmcRecord> recs;
            uint64_t seq = 0;
            if (collect_ring(buf, 0, kEarlyCapacity, -1, dopts.filter,
                             recs, seq, err)) {
                for (const SmcRecord& r : recs) {
                    if (r.seq >= last_early)
                        print_record(r.seq, r, dopts.full);
                }
            }
            last_early = e.write_seq;
        }
        if (c.valid(kContCapacity) && c.write_seq > last_cont) {
            uint64_t start = last_cont;
            uint64_t end = c.write_seq;
            for (uint64_t s = start; s < end; ++s) {
                uint64_t slot = s % kContCapacity;
                uint64_t off = kContOff + LOKI_EL3_RING_HDR_SIZE +
                               slot * LOKI_EL3_RING_REC_SIZE;
                SmcRecord rec;
                if (!read_record(buf, off, rec)) break;
                if (!rec.crc_ok || rec.seq != s ||
                    rec.boot_id != c.boot_id) continue;
                if (record_matches(rec, dopts.filter))
                    print_record(s, rec, dopts.full);
            }
            last_cont = end;
        }
    }
    std::printf("\nsec: stopped.\n");
    return 0;
}

bool verify_ring(const std::vector<uint8_t>& buf, uint32_t base_off,
                 uint32_t capacity, const char* name) {
    if (base_off + LOKI_EL3_RING_HDR_SIZE > buf.size()) {
        std::printf("verify: %s: ring offset out of range\n", name);
        return false;
    }
    RingHeader h = parse_ring_header(buf.data() + base_off,
                                     buf.size() - base_off);
    std::printf("verify: %s header magic=0x%08x version=%u capacity=%u "
                "rec_size=%u hdr_crc=%s boot_id=0x%08x boot_cntpct=%llu\n",
                name, h.magic, h.version, h.capacity, h.rec_size,
                h.hdr_crc_ok ? "ok" : "BAD",
                h.boot_id,
                static_cast<unsigned long long>(h.boot_cntpct));
    if (!h.valid(capacity)) {
        // Header is damaged; records are self-describing (CRC + seq).
        std::map<uint64_t, SmcRecord> recovered;
        for (uint32_t slot = 0; slot < capacity; ++slot) {
            uint64_t off = base_off + LOKI_EL3_RING_HDR_SIZE +
                           static_cast<uint64_t>(slot) *
                               LOKI_EL3_RING_REC_SIZE;
            SmcRecord rec;
            if (!read_record(buf, off, rec)) break;
            if (rec.crc_ok) recovered[rec.seq] = rec;
        }
        uint64_t st[4] = {0, 0, 0, 0};
        for (const auto& kv : recovered)
            st[(kv.second.flags >> LOKI_SMC_FLAG_STAGE_SHIFT) & 3U]++;
        std::printf("verify: %s header invalid; recovered %zu record(s) "
                    "by CRC (stages LK=%llu U-Boot=%llu OS=%llu HYP=%llu)\n",
                    name, recovered.size(),
                    (unsigned long long)st[0], (unsigned long long)st[1],
                    (unsigned long long)st[2], (unsigned long long)st[3]);
        return false;
    }
    if (h.damaged()) {
        std::printf("verify: %s header is flagged DAMAGED\n", name);
    }
    uint64_t total = h.write_seq;
    uint64_t count = total < capacity ? total : capacity;
    uint64_t start = total - count;
    uint64_t good = 0, bad = 0, seq_bad = 0, boot_bad = 0;
    uint64_t st[4] = {0, 0, 0, 0};
    uint64_t markers = 0;
    for (uint64_t seq = start; seq < total; ++seq) {
        uint64_t slot = seq % capacity;
        uint64_t off = base_off + LOKI_EL3_RING_HDR_SIZE +
                       slot * LOKI_EL3_RING_REC_SIZE;
        SmcRecord rec;
        if (!read_record(buf, off, rec)) break;
        if (!rec.crc_ok) {
            bad++;
            std::printf("verify: %s damaged record seq=%llu fid=0x%08x "
                        "stored_crc=0x%08x\n", name,
                        static_cast<unsigned long long>(seq), rec.fid,
                        rec.crc32);
            continue;
        }
        if (rec.seq != seq) {
            seq_bad++;
            std::printf("verify: %s seq mismatch slot=%llu record_seq=%llu\n",
                        name, static_cast<unsigned long long>(seq),
                        static_cast<unsigned long long>(rec.seq));
            continue;
        }
        if (rec.boot_id != h.boot_id) {
            boot_bad++;
            std::printf("verify: %s boot_id mismatch seq=%llu record=0x%08x "
                        "header=0x%08x\n", name,
                        static_cast<unsigned long long>(seq),
                        rec.boot_id, h.boot_id);
        }
        good++;
        st[(rec.flags >> LOKI_SMC_FLAG_STAGE_SHIFT) & 3U]++;
        if (rec.is_marker()) markers++;
    }
    std::printf("verify: %s records good=%llu damaged=%llu seq_bad=%llu "
                "boot_mismatch=%llu markers=%llu stages LK=%llu U-Boot=%llu "
                "OS=%llu HYP=%llu\n",
                name, (unsigned long long)good, (unsigned long long)bad,
                (unsigned long long)seq_bad, (unsigned long long)boot_bad,
                (unsigned long long)markers,
                (unsigned long long)st[0], (unsigned long long)st[1],
                (unsigned long long)st[2], (unsigned long long)st[3]);
    return !h.damaged() && bad == 0 && seq_bad == 0 && boot_bad == 0;
}

int do_verify(const RuntimeOpts& opts, const DumpOpts& dopts) {
    std::vector<uint8_t> buf;
    std::string err;
    if (!load_ring(opts, dopts.file, buf, err)) {
        std::fprintf(stderr, "[!] %s\n", err.c_str());
        return 1;
    }
    bool ok = verify_ring(buf, 0, kEarlyCapacity, "early");
    ok = verify_ring(buf, kContOff, kContCapacity, "continuous") && ok;
    std::printf("verify: %s\n", ok ? "OK" : "FAILED");
    return ok ? 0 : 1;
}

int cmd_smc_dump(const RuntimeOpts& opts, int argc, char** argv) {
    DumpOpts dopts;
    for (int i = 0; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "secure") {
            dopts.filter = kWorldSecure;
        } else if (a == "normal") {
            dopts.filter = kWorldNormal;
        } else if (a == "all") {
            dopts.filter = kWorldAll;
        } else if (a == "--all") {
            dopts.all = true;
        } else if (a == "--follow" || a == "-f") {
            dopts.follow = true;
        } else if (a == "--full") {
            dopts.full = true;
        } else if (a == "--compact") {
            dopts.full = false;
        } else if (a == "--summary") {
            dopts.summary = true;
        } else if (a == "--coverage") {
            dopts.coverage = true;
        } else if (a == "--verify") {
            dopts.verify = true;
        } else if (a == "--tail" && i + 1 < argc) {
            int64_t v = 0;
            if (!parse_i64(argv[++i], v) || v < 0) {
                std::fprintf(stderr, "[!] Bad --tail value: %s\n",
                             argv[i]);
                return 2;
            }
            dopts.tail = v;
            dopts.tail_explicit = true;
        } else if (a == "--file" && i + 1 < argc) {
            dopts.file = argv[++i];
        } else if (a == "-h" || a == "--help") {
            print_smc_help();
            return 0;
        } else {
            std::fprintf(stderr, "[!] Unknown smc dump argument: %s\n", a.c_str());
            print_smc_help();
            return 2;
        }
    }
    if ((dopts.summary || dopts.coverage) && !dopts.tail_explicit)
        dopts.all = true;
    if (dopts.verify)
        return do_verify(opts, dopts);
    if (dopts.coverage)
        return do_coverage(opts, dopts);
    if (dopts.follow)
        return do_dump_follow(opts, dopts);
    return do_dump_once(opts, dopts);
}

int cmd_smc_save(const RuntimeOpts& opts, const std::string& file) {
    std::vector<uint8_t> buf;
    std::string err;
    if (!read_dram_region(opts.ring_phys, kRingSize, buf, err)) {
        std::fprintf(stderr, "[!] %s\n", err.c_str());
        return 1;
    }
    if (buf.size() != kRingSize) {
        std::fprintf(stderr, "[!] Short read of SMC ring: got %zu bytes\n",
                     buf.size());
        return 1;
    }
    if (!write_file_bytes(file, buf.data(), buf.size(), err)) {
        std::fprintf(stderr, "[!] %s\n", err.c_str());
        return 1;
    }
    std::printf("[+] Saved live SMC ring (%zu B) to %s\n",
                buf.size(), file.c_str());
    std::printf("    Read it on Android with: loki sec smc dump --file %s\n",
                file.c_str());
    return 0;
}

}  // namespace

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
        "  config filter <mask>  Set SMC filter mask persistently; bit3=PSCI\n"
        "                      skip, bit6=secure-world only, bit7=no coalescing\n"
        "                      (raw target FIDs; takes effect next boot via\n"
        "                      U-Boot or `sec filter` live)\n"
        "  smc dump [secure|normal] [--tail N] [--all] [--follow|-f]\n"
        "           [--full|--compact] [--summary] [--coverage] [--verify]\n"
        "                      Dump the SMC ring: early ring (all records)\n"
        "                      then the continuous ring (last N, default 16).\n"
        "                      secure = normal-world flag clear only;\n"
        "                      normal = normal-world flag set only.\n"
        "                      --full prints one key=value line per record\n"
        "                      (a1..a4, r0..r3, untouched mask); default is\n"
        "                      compact. --summary groups by fid+a1 and lists\n"
        "                      distinct args/returns with counts (all\n"
        "                      continuous records unless --tail is set).\n"
        "                      --coverage reports known/unknown FIDs with\n"
        "                      first occurrence and total counts.\n"
        "                      --verify validates header and record CRCs,\n"
        "                      seq gaps and boot IDs, and prints stage tags.\n"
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
        "    + 448 KiB continuous (circular). Each record is 112 bytes\n"
        "    (v4: seq, boot_id, CRC32; 128-byte header).\n"
        "  - Sec tracing is for timing: when SMCs happen, in what order.\n"
        "  - Android has no /dev/mem; uses /proc/atf_log/raw_dump_all\n"
        "    (`loki sec smc save`), copy the file to Android, then\n"
        "    `loki sec smc dump --file <PATH>`.\n");
}

void print_smc_help() {
    std::printf(
        "Usage: loki sec smc <dump|save> [ARGS]\n"
        "\n"
        "  dump [secure|normal|all] [--tail N] [--all] [--follow|-f]\n"
        "       [--full|--compact] [--summary] [--coverage] [--verify]\n"
        "       [--file <PATH>]\n"
        "      Dump the SMC ring. Early ring first (all records),\n"
        "      then the continuous ring (last N, default 16).\n"
        "      --all dumps all continuous-ring records.\n"
        "      --full prints one key=value line per record (all args\n"
        "      and returns r0..r3, plus untouched bitmask).\n"
        "      --summary groups by fid+a1 with distinct args/returns\n"
        "      and counts; defaults continuous to --all unless --tail.\n"
        "      --coverage reports known/unknown FIDs with first\n"
        "      occurrence and total counts.\n"
        "      --verify checks header/record CRC32, seq gaps, boot_id\n"
        "      and prints handoff stage counts (read-only).\n"
        "      --follow streams new records until Ctrl+C (live ring\n"
        "      only, not with --file).\n"
        "      --file reads a saved ring file instead of /dev/mem.\n"
        "  save <FILE>\n"
        "      Save the live ring (512 KiB) to a file.\n");
}

int sec_main(int argc, char** argv, const RuntimeOpts& opts) {
    if (argc < 1) {
        print_sec_help();
        return 0;
    }
    std::string cmd = argv[0];
    if (cmd == "status") {
        if (argc != 1) {
            std::fprintf(stderr, "[!] `loki sec status` takes no arguments\n");
            return 2;
        }
        return cmd_status(opts);
    }
    if (cmd == "config") {
        if (argc < 2) {
            std::fprintf(stderr, "[!] `loki sec config` needs show|on|off\n");
            return 2;
        }
        std::string sub = argv[1];
        if (sub == "show" && argc == 2) return cmd_config_show(opts);
        if (sub == "on" && argc == 2) return cmd_config_set(opts, 1);
        if (sub == "off" && argc == 2) return cmd_config_set(opts, 0);
        if (sub == "filter" && argc == 3) {
            uint32_t mask = 0;
            if (!parse_u32_arg(argv[2], mask)) {
                std::fprintf(stderr, "[!] Bad filter mask: %s\n", argv[2]);
                return 2;
            }
            return cmd_config_set_filter(opts, mask);
        }
        std::fprintf(stderr, "[!] Unknown config subcommand: %s\n", sub.c_str());
        return 2;
    }
    if (cmd == "smc") {
        if (argc < 2) {
            print_smc_help();
            return 0;
        }
        std::string sub = argv[1];
        if (sub == "dump") return cmd_smc_dump(opts, argc - 2, argv + 2);
        if (sub == "save") {
            if (argc != 3) {
                std::fprintf(stderr,
                             "[!] `loki sec smc save` needs a file path\n");
                return 2;
            }
            return cmd_smc_save(opts, argv[2]);
        }
        std::fprintf(stderr, "[!] Unknown smc subcommand: %s\n", sub.c_str());
        print_smc_help();
        return 2;
    }
    if (cmd == "-h" || cmd == "--help") {
        print_sec_help();
        return 0;
    }
    std::fprintf(stderr, "[!] Unknown sec command: %s\n\n", cmd.c_str());
    print_sec_help();
    return 2;
}

}  // namespace loki

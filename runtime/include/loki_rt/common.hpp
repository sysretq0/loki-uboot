// SPDX-License-Identifier: GPL-3.0-or-later
/*
 * runtime/include/loki_rt/common.hpp — Shared helpers for the Loki
 * runtime CLI (sec only).
 *
 * Ring layout and record format come from loki/sec/el3_abi.h, the
 * single source of truth. This header adds the runtime-side pieces:
 * the ring physical address, the `para` partition config format,
 * CRC32, little-endian helpers, /dev/mem reads, and para I/O.
 */
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include <sys/types.h>

// el3_abi.h is C11 and uses _Static_assert, which is not a C++
// keyword. Map it to C++ static_assert for this include only.
// (The hook header itself is not modified.)
#if defined(__cplusplus)
#define _Static_assert static_assert
#endif
extern "C" {
#include "el3_abi.h"
}
#if defined(__cplusplus)
#undef _Static_assert
#endif

static_assert(sizeof(off_t) == 8,
              "64-bit off_t required (-D_FILE_OFFSET_BITS=64)");
static_assert(sizeof(struct loki_smc_ring_hdr) == LOKI_EL3_RING_HDR_SIZE,
              "loki_smc_ring_hdr size mismatch");
static_assert(sizeof(struct loki_smc_rec) == LOKI_EL3_RING_REC_SIZE,
              "loki_smc_rec size mismatch");

namespace loki {

// SMC trace ring in DRAM. Must match
// loki/sec/targets/mt6789/target_config.h and
// board/mediatek/mt6789/sec.h. 512 KiB total: 64 KiB early
// (frozen) + 448 KiB continuous (circular). Ends at 0xBFFC0000,
// before the ATF log at 0xC0000000, no overlap.
constexpr uint64_t kRingPhys = 0xBFF40000ULL;
constexpr uint64_t kAtfLogBase = 0xBFE00000ULL;
constexpr uint32_t kRingSize = LOKI_EL3_RING_SIZE;          // 512 KiB
constexpr uint32_t kEarlySize = LOKI_EL3_EARLY_SIZE;        // 64 KiB
constexpr uint32_t kEarlyCapacity = LOKI_EL3_EARLY_CAPACITY;  // 818 (80 B)
constexpr uint32_t kContOff = LOKI_EL3_CONT_OFF;            // 64 KiB
constexpr uint32_t kContSize = LOKI_EL3_CONT_SIZE;          // 448 KiB
constexpr uint32_t kContCapacity = LOKI_EL3_CONT_CAPACITY;    // 5733 (80 B)

constexpr double kDefaultCntfrqHz = 13000000.0;

// Persistent sec config in the `para` partition (GPT partition 3,
// 512 KiB), at offset 0. 24 bytes. Must match
// board/mediatek/mt6789/sec.h. Temporary until boot_para vfat exists.
constexpr uint32_t kSecCfgMagic = 0x33454B4CU;  // "LKE3"
constexpr uint32_t kSecCfgVersion = 1U;
constexpr uint64_t kSecCfgOff = 0U;

struct SecCfg {
    uint32_t magic = 0;
    uint32_t version = 0;
    uint32_t enabled = 0;
    uint32_t filter_mask = 0;
    uint32_t flags = 0;
    uint32_t crc32 = 0;
    bool valid = false;
};

// Standard IEEE 802.3 CRC32 (matches U-Boot crc32() and LK CRC32).
uint32_t crc32_ieee(const uint8_t* data, size_t len);

// Parse unsigned integer accepting decimal, 0x/0X hex, 0 octal.
bool parse_u64(const std::string& s, uint64_t& out);
bool parse_i64(const std::string& s, int64_t& out);

std::string to_lower(const std::string& s);

// Little-endian wire read/write helpers (safe on packed buffers).
inline uint16_t rd_le16(const uint8_t* p) {
    return static_cast<uint16_t>(p[0]) |
           (static_cast<uint16_t>(p[1]) << 8);
}
inline uint32_t rd_le32(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) |
           (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) |
           (static_cast<uint32_t>(p[3]) << 24);
}
inline uint64_t rd_le64(const uint8_t* p) {
    return static_cast<uint64_t>(rd_le32(p)) |
           (static_cast<uint64_t>(rd_le32(p + 4)) << 32);
}
inline void wr_le32(uint8_t* p, uint32_t v) {
    p[0] = static_cast<uint8_t>(v & 0xFFU);
    p[1] = static_cast<uint8_t>((v >> 8) & 0xFFU);
    p[2] = static_cast<uint8_t>((v >> 16) & 0xFFU);
    p[3] = static_cast<uint8_t>((v >> 24) & 0xFFU);
}
inline void wr_le64(uint8_t* p, uint64_t v) {
    wr_le32(p, static_cast<uint32_t>(v & 0xFFFFFFFFULL));
    wr_le32(p + 4, static_cast<uint32_t>((v >> 32) & 0xFFFFFFFFULL));
}

// Read a whole file into a byte vector. Returns false on error,
// with err set.
bool read_file_bytes(const std::string& path,
                     std::vector<uint8_t>& out,
                     std::string& err);

// Write bytes to a file (truncate + create). Returns false on error.
bool write_file_bytes(const std::string& path,
                      const uint8_t* data, size_t len,
                      std::string& err);

// Read `size` bytes of physical DRAM at `phys_addr` via /dev/mem.
// Returns false on error (no /dev/mem, no permission, short read).
// On Android /dev/mem does not exist; use a saved file instead
// (see `loki sec smc save` / `--file`).
bool read_dram_region(uint64_t phys_addr,
                      size_t size,
                      std::vector<uint8_t>& out,
                      std::string& err);

// Find the `para` block device. explicit_dev wins if non-empty.
// Otherwise tries /dev/block/by-name/para, /dev/disk/by-partlabel/para,
// then scans /sys/class/block for PARTNAME=para.
bool find_para_dev(const std::string& explicit_dev,
                   std::string& out_path,
                   std::string& err);

// Read/write a slice of the `para` block device at byte offset.
bool read_para_slice(const std::string& dev_path,
                     uint64_t offset,
                     size_t size,
                     std::vector<uint8_t>& out,
                     std::string& err);
bool write_para_slice(const std::string& dev_path,
                      uint64_t offset,
                      const uint8_t* data, size_t len,
                      std::string& err);

// Encode / decode the 24-byte sec config blob (CRC32 over first 20).
std::vector<uint8_t> encode_sec_cfg(uint32_t enabled, uint32_t filter_mask,
                                    uint32_t flags);
SecCfg parse_sec_cfg(const uint8_t* buf, size_t len);

}  // namespace loki

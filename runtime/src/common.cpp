// SPDX-License-Identifier: GPL-3.0-or-later
/*
 * runtime/src/common.cpp — Shared helpers for the Loki runtime CLI.
 *
 * CRC32, integer parsing, file I/O, /dev/mem reads, and `para`
 * partition lookup. Adapted in shape from old Loki
 * runtime/src/common.cpp, rewritten for the new fork: sec only,
 * 512 KiB ring, `para` partition (not boot_para), /dev/mem with
 * /proc/atf_log/raw_dump_all fallback, no hyp/telemetry.
 */
#include "loki_rt/common.hpp"

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dirent.h>
#include <fcntl.h>
#include <string>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

namespace loki {

namespace {

std::string errno_str(int e) {
    const char* msg = std::strerror(e);
    if (msg != nullptr) return std::string(msg);
    return "errno " + std::to_string(e);
}

bool path_exists(const char* path) {
    struct stat st {};
    return ::stat(path, &st) == 0;
}

}  // namespace

uint32_t crc32_ieee(const uint8_t* data, size_t len) {
    static uint32_t table[256];
    static bool ready = false;
    if (!ready) {
        for (uint32_t i = 0; i < 256; ++i) {
            uint32_t c = i;
            for (int k = 0; k < 8; ++k)
                c = (c & 1U) ? (0xEDB88320U ^ (c >> 1)) : (c >> 1);
            table[i] = c;
        }
        ready = true;
    }
    uint32_t crc = 0xFFFFFFFFU;
    for (size_t i = 0; i < len; ++i)
        crc = table[(crc ^ data[i]) & 0xFFU] ^ (crc >> 8);
    return crc ^ 0xFFFFFFFFU;
}

bool parse_u64(const std::string& s, uint64_t& out) {
    if (s.empty()) return false;
    char* end = nullptr;
    errno = 0;
    unsigned long long v = std::strtoull(s.c_str(), &end, 0);
    if (errno != 0 || end == s.c_str() || *end != '\0') return false;
    out = static_cast<uint64_t>(v);
    return true;
}

bool parse_i64(const std::string& s, int64_t& out) {
    if (s.empty()) return false;
    char* end = nullptr;
    errno = 0;
    long long v = std::strtoll(s.c_str(), &end, 0);
    if (errno != 0 || end == s.c_str() || *end != '\0') return false;
    out = static_cast<int64_t>(v);
    return true;
}

std::string to_lower(const std::string& s) {
    std::string out = s;
    for (char& c : out) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return out;
}

bool read_file_bytes(const std::string& path,
                     std::vector<uint8_t>& out,
                     std::string& err) {
    int fd = ::open(path.c_str(), O_RDONLY);
    if (fd < 0) {
        err = "Failed to open '" + path + "': " + errno_str(errno);
        return false;
    }
    out.clear();
    uint8_t chunk[65536];
    for (;;) {
        ssize_t n = ::read(fd, chunk, sizeof(chunk));
        if (n < 0) {
            if (errno == EINTR) continue;
            err = "Failed to read '" + path + "': " + errno_str(errno);
            ::close(fd);
            return false;
        }
        if (n == 0) break;
        out.insert(out.end(), chunk, chunk + n);
    }
    ::close(fd);
    return true;
}

bool write_file_bytes(const std::string& path,
                      const uint8_t* data, size_t len,
                      std::string& err) {
    int fd = ::open(path.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) {
        err = "Failed to open '" + path + "' for writing: " + errno_str(errno);
        return false;
    }
    size_t wrote = 0;
    while (wrote < len) {
        ssize_t n = ::write(fd, data + wrote, len - wrote);
        if (n < 0) {
            if (errno == EINTR) continue;
            err = "Failed to write '" + path + "': " + errno_str(errno);
            ::close(fd);
            return false;
        }
        wrote += static_cast<size_t>(n);
    }
    if (::close(fd) != 0) {
        err = "Failed to close '" + path + "': " + errno_str(errno);
        return false;
    }
    return true;
}

bool read_dram_region(uint64_t phys_addr,
                      size_t size,
                      std::vector<uint8_t>& out,
                      std::string& err) {
    if (size == 0) {
        out.clear();
        return true;
    }
    std::string devmem_err;
    int fd = ::open("/dev/mem", O_RDONLY | O_SYNC);
    if (fd >= 0) {
        const long page = ::sysconf(_SC_PAGESIZE);
        if (page > 0) {
            uint64_t base = phys_addr & ~static_cast<uint64_t>(page - 1);
            uint64_t off_in_page = phys_addr - base;
            size_t map_len = static_cast<size_t>(off_in_page + size);
            void* map = ::mmap(nullptr, map_len, PROT_READ, MAP_SHARED, fd,
                               static_cast<off_t>(base));
            if (map != MAP_FAILED) {
                out.resize(size);
                /* Volatile-safe aligned copy: ATF log memory is mapped NC. */
                const volatile uint8_t* src =
                    static_cast<const volatile uint8_t*>(map) + off_in_page;
                uint8_t* dst = out.data();
                size_t n = size;
                while (n > 0 && (reinterpret_cast<uintptr_t>(src) & 3U) != 0U) {
                    *dst++ = *src++;
                    --n;
                }
                while (n >= 4U) {
                    uint32_t word = *reinterpret_cast<const volatile uint32_t*>(src);
                    std::memcpy(dst, &word, sizeof(word));
                    src += 4U;
                    dst += 4U;
                    n -= 4U;
                }
                while (n > 0) {
                    *dst++ = *src++;
                    --n;
                }
                ::munmap(map, map_len);
                ::close(fd);
                return true;
            }
            devmem_err = std::string("mmap(/dev/mem @ 0x") +
                         std::to_string(phys_addr) + "): " + errno_str(errno);
        } else {
            devmem_err = "sysconf(_SC_PAGESIZE) failed";
        }
        ::close(fd);
    } else {
        devmem_err = std::string("open(/dev/mem): ") + errno_str(errno);
    }

    /*
     * Stock Android has no /dev/mem, but MediaTek's atf_logger exposes
     * the atf-log-reserved region (0xBFE00000..0xC0000000) through
     * /proc/atf_log/raw_dump_all. The Loki ring at 0xBFF40000 lives
     * inside that region on purpose, so read it through that proc file.
     */
    static const char* const kAtfRaw = "/proc/atf_log/raw_dump_all";
    std::string proc_err;
    std::vector<uint8_t> raw;
    if (path_exists(kAtfRaw) && read_file_bytes(kAtfRaw, raw, proc_err)) {
        if (phys_addr >= kAtfLogBase) {
            uint64_t rel = phys_addr - kAtfLogBase;
            if (rel <= raw.size() && size <= raw.size() - static_cast<size_t>(rel)) {
                out.assign(raw.begin() + static_cast<std::ptrdiff_t>(rel),
                           raw.begin() + static_cast<std::ptrdiff_t>(rel + size));
                return true;
            }
        }
        char buf[224];
        std::snprintf(buf, sizeof(buf),
                      "0x%llX+0x%zX is outside %s [0x%llX..0x%llX)",
                      static_cast<unsigned long long>(phys_addr), size, kAtfRaw,
                      static_cast<unsigned long long>(kAtfLogBase),
                      static_cast<unsigned long long>(kAtfLogBase + raw.size()));
        err = buf;
        return false;
    }

    if (!devmem_err.empty() && !proc_err.empty())
        err = "Neither /dev/mem (" + devmem_err + ") nor " + kAtfRaw +
              " (" + proc_err + ") is readable";
    else if (!devmem_err.empty())
        err = "Neither /dev/mem (" + devmem_err + ") nor " + kAtfRaw +
              " is readable";
    else if (!proc_err.empty())
        err = "/dev/mem missing and " + std::string(kAtfRaw) + " unreadable (" +
              proc_err + ")";
    else
        err = "Neither /dev/mem nor /proc/atf_log/raw_dump_all is readable";
    return false;
}
bool find_para_dev(const std::string& explicit_dev,
                   std::string& out_path,
                   std::string& err) {
    if (!explicit_dev.empty()) {
        out_path = explicit_dev;
        return true;
    }
    static const char* const kCandidates[] = {
        "/dev/block/by-name/para",
        "/dev/disk/by-partlabel/para",
        "/dev/block/platform/11230000.ufshci/by-name/para",
    };
    for (const char* c : kCandidates) {
        if (path_exists(c)) {
            out_path = c;
            return true;
        }
    }
    // Fallback: scan /sys/class/block for PARTNAME=para.
    DIR* dir = ::opendir("/sys/class/block");
    if (dir != nullptr) {
        struct dirent* ent = nullptr;
        while ((ent = ::readdir(dir)) != nullptr) {
            if (ent->d_name[0] == '.') continue;
            std::string uevent_path =
                std::string("/sys/class/block/") + ent->d_name + "/uevent";
            std::vector<uint8_t> raw;
            std::string ignore_err;
            if (!read_file_bytes(uevent_path, raw, ignore_err)) continue;
            std::string content(reinterpret_cast<const char*>(raw.data()),
                                raw.size());
            if (content.find("PARTNAME=para\n") == std::string::npos &&
                !(content.size() >= 14 &&
                  content.compare(content.size() - 14, 14,
                                  "PARTNAME=para") == 0))
                continue;
            std::string dev_a = std::string("/dev/") + ent->d_name;
            std::string dev_b = std::string("/dev/block/") + ent->d_name;
            if (path_exists(dev_a.c_str())) {
                out_path = dev_a;
                ::closedir(dir);
                return true;
            }
            if (path_exists(dev_b.c_str())) {
                out_path = dev_b;
                ::closedir(dir);
                return true;
            }
        }
        ::closedir(dir);
    }
    err = "Could not locate `para` block device; pass --dev /dev/... explicitly";
    return false;
}

bool read_para_slice(const std::string& dev_path,
                     uint64_t offset,
                     size_t size,
                     std::vector<uint8_t>& out,
                     std::string& err) {
    int fd = ::open(dev_path.c_str(), O_RDONLY);
    if (fd < 0) {
        err = "Failed to open '" + dev_path + "': " + errno_str(errno);
        return false;
    }
    out.resize(size);
    size_t got = 0;
    while (got < size) {
        ssize_t n = ::pread(fd, out.data() + got, size - got,
                            static_cast<off_t>(offset + got));
        if (n < 0) {
            if (errno == EINTR) continue;
            err = "Failed to read '" + dev_path + "': " + errno_str(errno);
            ::close(fd);
            return false;
        }
        if (n == 0) {
            out.resize(got);
            break;
        }
        got += static_cast<size_t>(n);
    }
    ::close(fd);
    return true;
}

bool write_para_slice(const std::string& dev_path,
                      uint64_t offset,
                      const uint8_t* data, size_t len,
                      std::string& err) {
    int fd = ::open(dev_path.c_str(), O_RDWR);
    if (fd < 0) {
        err = "Failed to open '" + dev_path + "' for writing: " + errno_str(errno);
        return false;
    }
    size_t wrote = 0;
    while (wrote < len) {
        ssize_t n = ::pwrite(fd, data + wrote, len - wrote,
                             static_cast<off_t>(offset + wrote));
        if (n < 0) {
            if (errno == EINTR) continue;
            err = "Failed to write '" + dev_path + "': " + errno_str(errno);
            ::close(fd);
            return false;
        }
        wrote += static_cast<size_t>(n);
    }
    if (::fsync(fd) != 0) {
        err = "Failed to sync '" + dev_path + "': " + errno_str(errno);
        ::close(fd);
        return false;
    }
    ::close(fd);
    return true;
}

std::vector<uint8_t> encode_sec_cfg(uint32_t enabled, uint32_t filter_mask,
                                    uint32_t flags) {
    std::vector<uint8_t> out(24, 0);
    wr_le32(out.data() + 0, kSecCfgMagic);
    wr_le32(out.data() + 4, kSecCfgVersion);
    wr_le32(out.data() + 8, enabled);
    wr_le32(out.data() + 12, filter_mask);
    wr_le32(out.data() + 16, flags);
    wr_le32(out.data() + 20, crc32_ieee(out.data(), 20));
    return out;
}

SecCfg parse_sec_cfg(const uint8_t* buf, size_t len) {
    SecCfg c;
    if (len < 24) return c;
    c.magic = rd_le32(buf + 0);
    c.version = rd_le32(buf + 4);
    c.enabled = rd_le32(buf + 8);
    c.filter_mask = rd_le32(buf + 12);
    c.flags = rd_le32(buf + 16);
    c.crc32 = rd_le32(buf + 20);
    c.valid = (c.magic == kSecCfgMagic &&
               c.version == kSecCfgVersion &&
               c.crc32 == crc32_ieee(buf, 20));
    return c;
}

}  // namespace loki

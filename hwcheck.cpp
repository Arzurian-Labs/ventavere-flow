/* hwcheck: report RAM, disk, and NPU-device status and flag limit violations.
 * Read-only. Zero dependencies (POSIX stat/access only).
 *
 * usage: hwcheck [--tsv] [--min-ram-gb N] [--max-root-pct N] [--path P ...]
 * exit:  0 = within limits, 1 = a limit is violated, 2 = usage or read error
 *
 * Thresholds come from flags (compiled-in defaults otherwise). The Frontend
 * passes values from config.json as flags, so this tool never reads config.
 */
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <charconv>
#include <cstdint>
#include <filesystem>
#include <format>
#include <fstream>
#include <iostream>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace fs = std::filesystem;

constexpr double kGiB = 1024.0 * 1024.0 * 1024.0;
constexpr const char* kNpuPath = "/dev/accel/accel0";

struct DiskInfo {
    std::string path;
    std::uintmax_t capacity = 0;
    std::uintmax_t used_bytes = 0;    /* capacity minus all unused blocks */
    std::uintmax_t free_bytes = 0;    /* what a normal user can still write (df "Avail") */
    std::uintmax_t dev_id = 0;        /* st_dev: which filesystem this path is on */
    std::string same_fs_as;           /* earlier path on the same filesystem, or "" */
    bool ok = false;                  /* false if the volume could not be read */
};

struct HwInfo {
    std::uintmax_t mem_total = 0;        /* bytes */
    std::uintmax_t mem_available = 0;    /* bytes */
    std::vector<DiskInfo> disks;         /* "/" first, "/home" second, then extras */
    bool npu_present = false;            /* informational only: never a warning */
    bool npu_accessible = false;         /* readable and writable by this user */
};

struct Limits {
    double min_ram_gb = 4.0;      /* warn if MemAvailable is below this */
    double max_root_pct = 50.0;   /* warn if "/" is more than this % used */
};

/* ---- reading the machine ----------------------------------------------- */

/* "MemTotal:   31373000 kB" -> bytes. /proc/meminfo reports KiB. */
static bool parse_meminfo_line(const std::string& line, std::string_view label,
                               std::uintmax_t& out) {
    if (!line.starts_with(label)) {
        return false;
    }
    std::size_t pos = label.size();
    while (pos < line.size() && line[pos] == ' ') {
        ++pos;
    }
    std::uintmax_t kib = 0;
    const char* last = line.data() + line.size();
    const auto [ptr, ec] = std::from_chars(line.data() + pos, last, kib);
    if (ec != std::errc()) {
        return false;
    }
    out = kib * 1024;
    return true;
}

static bool read_meminfo(HwInfo& hw) {
    std::ifstream in("/proc/meminfo");
    if (!in) {
        return false;
    }
    bool have_total = false;
    bool have_available = false;
    std::string line;
    while (std::getline(in, line)) {
        if (parse_meminfo_line(line, "MemTotal:", hw.mem_total)) {
            have_total = true;
        } else if (parse_meminfo_line(line, "MemAvailable:", hw.mem_available)) {
            have_available = true;
        }
    }
    return have_total && have_available;
}

static DiskInfo read_disk(const std::string& path) {
    DiskInfo d;
    d.path = path;
    std::error_code ec;
    const fs::space_info si = fs::space(path, ec);
    if (ec) {
        return d;    /* ok stays false */
    }
    struct stat st;
    if (stat(path.c_str(), &st) != 0) {
        return d;
    }
    d.capacity = si.capacity;
    d.used_bytes = si.capacity - si.free;
    d.free_bytes = si.available;
    d.dev_id = static_cast<std::uintmax_t>(st.st_dev);
    d.ok = true;
    return d;
}

/* Mark every disk that shares a filesystem with an earlier one */
static void mark_same_filesystems(std::vector<DiskInfo>& disks) {
    for (std::size_t i = 1; i < disks.size(); ++i) {
        if (!disks[i].ok) {
            continue;
        }
        for (std::size_t j = 0; j < i; ++j) {
            if (disks[j].ok && disks[j].dev_id == disks[i].dev_id) {
                disks[i].same_fs_as = disks[j].path;
                break;
            }
        }
    }
}

static void read_npu(HwInfo& hw) {
    std::error_code ec;
    hw.npu_present = fs::exists(kNpuPath, ec) && !ec;
    hw.npu_accessible = hw.npu_present && access(kNpuPath, R_OK | W_OK) == 0;
}

/* Same formula as df: used / (used + available), so the numbers match df */
static double used_pct(const DiskInfo& d) {
    const std::uintmax_t total = d.used_bytes + d.free_bytes;
    if (total == 0) {
        return 0.0;
    }
    return 100.0 * static_cast<double>(d.used_bytes) / static_cast<double>(total);
}

/* Parse a whole string as a double; false on garbage or trailing characters */
static bool parse_double(const char* text, double& out) {
    const std::string_view s(text);
    const char* last = s.data() + s.size();
    const auto [ptr, ec] = std::from_chars(s.data(), last, out);
    return ec == std::errc() && ptr == last;
}

/* ---- deciding ---------------------------------------------------------- */

/* Pure function: no I/O. One reason code per violation, in this order:
 *   ram_below_guard          MemAvailable is below the RAM guard
 *   root_over_limit          "/" is readable and used more than the limit
 *   disk_unreadable:<path>   one per unreadable disk, in disk order
 * (the spec lists RAM first, then disks in order). "/home" and extra paths
 * have no usage limit. The NPU line is informational and never a warning.
 */
static std::vector<std::string> evaluate(const HwInfo& hw, const Limits& lim) {
    std::vector<std::string> out;

    if (static_cast<double>(hw.mem_available) < lim.min_ram_gb * kGiB) {
        out.push_back("ram_below_guard");
    }
    for (const DiskInfo& d : hw.disks) {
        if (!d.ok) {
            out.push_back("disk_unreadable:" + d.path);
        } else if (d.path == "/" && used_pct(d) > lim.max_root_pct) {
            out.push_back("root_over_limit");
        }
    }
    return out;
}

/* ---- printing ---------------------------------------------------------- */

static const char* yes_no(bool v) {
    return v ? "yes" : "no";
}

static void print_report(const HwInfo& hw, const Limits& lim,
                         const std::vector<std::string>& warnings) {
    std::cout << std::format("RAM:  {:.1f} GiB available of {:.1f} GiB  (guard {:.1f} GiB)\n",
        hw.mem_available / kGiB, hw.mem_total / kGiB, lim.min_ram_gb);

    for (const DiskInfo& d : hw.disks) {
        if (!d.ok) {
            std::cout << std::format("Disk: {:<6} unreadable\n", d.path);
            continue;
        }
        std::cout << std::format("Disk: {:<6} {:>5.1f}% used  {:.1f} GiB free of {:.1f} GiB",
            d.path, used_pct(d), d.free_bytes / kGiB, d.capacity / kGiB);
        if (!d.same_fs_as.empty()) {
            std::cout << "  (same filesystem as " << d.same_fs_as << ")";
        }
        std::cout << '\n';
    }
    std::cout << std::format("Limit: / may be at most {:.1f}% used\n", lim.max_root_pct);
    std::cout << std::format("NPU:  {} present: {}, accessible by this user: {}\n",
        kNpuPath, yes_no(hw.npu_present), yes_no(hw.npu_accessible));

    if (warnings.empty()) {
        std::cout << "Status: OK\n";
        return;
    }
    std::cout << "Status: WARN\n";
    for (const std::string& w : warnings) {
        std::cout << "  - " << w << '\n';
    }
}

/* Format version 1, tab-separated, one record per line (see SPEC.md 3b) */
static void print_tsv(const HwInfo& hw, const std::vector<std::string>& warnings) {
    std::cout << "#vflow-hw\t1\n";
    std::cout << "mem_total_bytes\t" << hw.mem_total << '\n';
    std::cout << "mem_available_bytes\t" << hw.mem_available << '\n';

    for (const DiskInfo& d : hw.disks) {
        if (!d.ok) {
            continue;    /* unreadable disks show up as warn lines instead */
        }
        std::cout << "disk\t" << d.path << '\t' << d.capacity << '\t' << d.free_bytes
                  << '\t' << std::format("{:.1f}", used_pct(d)) << '\t'
                  << (d.same_fs_as.empty() ? "-" : d.same_fs_as) << '\n';
    }

    std::cout << "npu\t" << kNpuPath << '\t' << yes_no(hw.npu_present) << '\t'
              << yes_no(hw.npu_accessible) << '\n';

    std::cout << "status\t" << (warnings.empty() ? "OK" : "WARN") << '\n';
    for (const std::string& w : warnings) {
        std::cout << "warn\t" << w << '\n';
    }
}

/* ---- main -------------------------------------------------------------- */

int main(int argc, char* argv[]) {
    try {
        bool tsv = false;
        Limits lim;
        std::vector<std::string> paths = {"/", "/home"};

        for (int i = 1; i < argc; ++i) {
            const std::string a = argv[i];
            if (a == "--tsv") {
                tsv = true;
            } else if (a == "--min-ram-gb" || a == "--max-root-pct") {
                double value = 0.0;
                if (i + 1 >= argc || !parse_double(argv[i + 1], value) || value < 0.0) {
                    std::cerr << "error: " << a << " needs a non-negative number\n";
                    return 2;
                }
                if (a == "--min-ram-gb") {
                    lim.min_ram_gb = value;
                } else {
                    lim.max_root_pct = value;
                }
                ++i;    /* skip the value we just consumed */
            } else if (a == "--path") {
                if (i + 1 >= argc) {
                    std::cerr << "error: --path needs a directory\n";
                    return 2;
                }
                const std::string p = argv[++i];
                /* a tab or newline would break the one-record-per-line TSV rule */
                if (p.empty() || p.find_first_of("\t\n") != std::string::npos) {
                    std::cerr << "error: --path value is empty or contains tab/newline\n";
                    return 2;
                }
                if (std::find(paths.begin(), paths.end(), p) == paths.end()) {
                    paths.push_back(p);
                }
            } else {
                std::cerr << "error: unknown argument: " << a << '\n'
                          << "usage: hwcheck [--tsv] [--min-ram-gb N] "
                             "[--max-root-pct N] [--path P ...]\n";
                return 2;
            }
        }

        HwInfo hw;
        if (!read_meminfo(hw)) {
            std::cerr << "error: cannot read MemTotal/MemAvailable from /proc/meminfo\n";
            return 2;
        }
        for (const std::string& p : paths) {
            hw.disks.push_back(read_disk(p));
        }
        mark_same_filesystems(hw.disks);
        read_npu(hw);

        const std::vector<std::string> warnings = evaluate(hw, lim);
        if (tsv) {
            print_tsv(hw, warnings);
        } else {
            print_report(hw, lim, warnings);
        }
        return warnings.empty() ? 0 : 1;
    } catch (const std::exception& e) {
        std::cerr << "error: " << e.what() << '\n';
        return 2;
    }
}

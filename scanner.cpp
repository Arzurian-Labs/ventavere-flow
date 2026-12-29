/* Include the libraries */
#include <iostream>
#include <cstdint>
#include <string>
#include <vector>
#include <algorithm>
#include <filesystem>
#include <unordered_map>
#include <unordered_set>
#include <system_error>
#include <array>
#include <bit>
#include <cctype>
#include <format>
#include <charconv>

// Declaring the namespace
namespace fs = std::filesystem;

struct FileRecord {
    fs::path rel_path;
    std::string ext;
    std::uintmax_t total_bytes = 0;
};

struct ExtStats {
    std::size_t count = 0;
    std::uintmax_t total_bytes = 0;
};

struct ScanResults {
    std::size_t total_files = 0;
    std::uintmax_t total_bytes = 0;
    std::unordered_map<std::string, ExtStats> by_ext;
    std::vector<FileRecord> files;
};

static std::string format_bytes (std::uintmax_t bytes) {
    if(bytes == 0) {
        return "0 B";
    }

    constexpr std::array<const char*, 5> units = {
        "B", "KiB", "MiB", "GiB", "TiB"
    };

    /* (bit_witdth(bytes) - 1) / 10 is 
        floor(log1024(bytes)) in O(1), no loop
    */
    const std::size_t i = std::min(
        static_cast<std::size_t>((std::bit_width(bytes) - 1) / 10),
        units.size() - 1
    );

    if(i == 0) { 
        return std::to_string(bytes) + " B";
    }

    const double scaled = static_cast<double>(bytes) /
        static_cast<double>(std::uintmax_t{1} << (i * 10));
    return std::format("{:.1f} {}", scaled, units[i]);    

}

/* Block 1: ".GZ" -> ".gz"; no extension (or a lone ".") -> "(no ext)" */
static std::string normalize_ext(const fs::path& p) {
    std::string ext = p.extension().string();

    if (ext.size() <= 1) {
        return "(no ext)";
    }

    for (char& c : ext) {
        /* cast to unsigned char first: tolower() is UB on negative values */
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return ext;
}

/* The directory names we never descend into (matches config.json) */
static std::unordered_set<std::string> default_ignore_names() {
    return {
        ".git", ".hg", ".svn", "__pycache__", "node_modules", ".venv",
        "venv", "target", "build", "dist", ".cache", ".nix-profile",
        ".ssh", ".gnupg", ".pki", ".claude", ".gemini"
    };
}

/* Block 2: true if this directory must be skipped without descending */
static bool should_ignore_dir(const fs::path& dir_path,
                              const std::unordered_set<std::string>& ignore_names) {
    if (ignore_names.contains(dir_path.filename().string())) {
        return true;
    }

    /* ".local/share/Trash" has three parts, so a name set cannot match it */
    return dir_path.generic_string().ends_with("/.local/share/Trash");
}

/* Block 3: walk the tree (read-only) and collect sizes per file and per ext */
static ScanResults scan_directory(const fs::path& root, int max_depth) {
    ScanResults results;
    const std::unordered_set<std::string> ignore = default_ignore_names();

    std::error_code ec;
    fs::recursive_directory_iterator it(
        root, fs::directory_options::skip_permission_denied, ec);
    if (ec) {
        return results;    /* root unreadable: report an empty scan */
    }

    const fs::recursive_directory_iterator end;
    while (it != end) {
        const fs::path path = it->path();
        std::error_code entry_ec;

        if (it->is_symlink(entry_ec)) {
            /* skip all symlinks: no loops, no escaping the root */
        } else if (it->is_directory(entry_ec)) {
            /* depth 0 = direct children of root */
            const bool too_deep = max_depth >= 0 && it.depth() >= max_depth;
            if (too_deep || should_ignore_dir(path, ignore)) {
                it.disable_recursion_pending();
            }
        } else if (it->is_regular_file(entry_ec)) {
            const std::uintmax_t size = it->file_size(entry_ec);
            if (!entry_ec) {
                FileRecord rec;
                rec.rel_path = path.lexically_relative(root);
                rec.ext = normalize_ext(path);
                rec.total_bytes = size;

                results.total_files += 1;
                results.total_bytes += size;
                results.by_ext[rec.ext].count += 1;
                results.by_ext[rec.ext].total_bytes += size;
                results.files.push_back(std::move(rec));
            }
        }

        it.increment(ec);
        if (ec) {
            break;    /* iterator is no longer valid: stop with what we have */
        }
    }
    return results;
}

/* Block 4: print totals, top extensions, top largest files (sorted copies) */
static void print_report(const ScanResults& results, std::size_t top_n) {
    /* copy the map into a vector so we can sort it */
    std::vector<std::pair<std::string, ExtStats>> exts(
        results.by_ext.begin(), results.by_ext.end());
    std::sort(exts.begin(), exts.end(), [](const auto& a, const auto& b) {
        if (a.second.total_bytes != b.second.total_bytes) {
            return a.second.total_bytes > b.second.total_bytes;
        }
        return a.first < b.first;    /* tie-break keeps output deterministic */
    });

    /* pointers into results.files: sorting them never touches the original */
    std::vector<const FileRecord*> biggest;
    biggest.reserve(results.files.size());
    for (const FileRecord& f : results.files) {
        biggest.push_back(&f);
    }
    std::sort(biggest.begin(), biggest.end(),
              [](const FileRecord* a, const FileRecord* b) {
        if (a->total_bytes != b->total_bytes) {
            return a->total_bytes > b->total_bytes;
        }
        return a->rel_path < b->rel_path;
    });

    std::cout << std::format("Total files: {}\n", results.total_files);
    std::cout << std::format("Total size:  {}\n\n", format_bytes(results.total_bytes));

    std::cout << "Top extensions by size:\n";
    for (std::size_t i = 0; i < std::min(top_n, exts.size()); ++i) {
        std::cout << std::format("  {:<12} {:>7} files  {:>10}\n",
            exts[i].first, exts[i].second.count,
            format_bytes(exts[i].second.total_bytes));
    }

    std::cout << "\nLargest files:\n";
    for (std::size_t i = 0; i < std::min(top_n, biggest.size()); ++i) {
        std::cout << std::format("  {:>10}  {}\n",
            format_bytes(biggest[i]->total_bytes),
            biggest[i]->rel_path.generic_string());
    }
}

/* Parse a whole string as an int; false on garbage or trailing characters */
static bool parse_int(const char* text, int& out) {
    const std::string_view s(text);
    const char* last = s.data() + s.size();
    const auto [ptr, ec] = std::from_chars(s.data(), last, out);
    return ec == std::errc() && ptr == last;
}

/* Block 5: scanner <directory> [max_depth] [top_n] */
int main(int argc, char* argv[]) {
    try {
        if (argc < 2 || argc > 4) {
            std::cerr << "usage: scanner <directory> [max_depth] [top_n]\n"
                         "  max_depth: -1 = unlimited, 0 = direct children (default 2)\n"
                         "  top_n:     rows per section (default 10)\n";
            return 2;
        }

        int max_depth = 2;
        int top_n = 10;
        if (argc >= 3 && !parse_int(argv[2], max_depth)) {
            std::cerr << "error: max_depth must be an integer\n";
            return 2;
        }
        if (argc >= 4 && (!parse_int(argv[3], top_n) || top_n < 0)) {
            std::cerr << "error: top_n must be a non-negative integer\n";
            return 2;
        }

        const fs::path root = argv[1];
        std::error_code ec;
        if (!fs::is_directory(root, ec)) {
            std::cerr << "error: not a readable directory: " << root.string() << '\n';
            return 1;
        }

        const ScanResults results = scan_directory(root, max_depth);
        print_report(results, static_cast<std::size_t>(top_n));
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "error: " << e.what() << '\n';
        return 1;
    }
}
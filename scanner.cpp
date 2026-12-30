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
static std::vector<std::pair<std::string, ExtStats>>
sorted_exts(const ScanResults& results) {
    /* copy the map into a vector so we can sort it */
    std::vector<std::pair<std::string, ExtStats>> exts(
        results.by_ext.begin(), results.by_ext.end());
    std::sort(exts.begin(), exts.end(), [](const auto& a, const auto& b) {
        if (a.second.total_bytes != b.second.total_bytes) {
            return a.second.total_bytes > b.second.total_bytes;
        }
        return a.first < b.first;    /* tie-break keeps output deterministic */
    });
    return exts;
}

/* pointers into results.files: sorting them never touches the original */
static std::vector<const FileRecord*> sorted_files(const ScanResults& results) {
    std::vector<const FileRecord*> files;
    files.reserve(results.files.size());
    for (const FileRecord& f : results.files) {
        files.push_back(&f);
    }
    std::sort(files.begin(), files.end(),
              [](const FileRecord* a, const FileRecord* b) {
        if (a->total_bytes != b->total_bytes) {
            return a->total_bytes > b->total_bytes;
        }
        return a->rel_path < b->rel_path;
    });
    return files;
}

static void print_report(const ScanResults& results, std::size_t top_n) {
    const auto exts = sorted_exts(results);
    const auto biggest = sorted_files(results);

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

/* Block 6a: keep one record per line by escaping tab, newline, CR, backslash */
static std::string escape_tsv(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    for (const char c : s) {
        switch (c) {
        case '\t': out += "\\t";  break;
        case '\n': out += "\\n";  break;
        case '\r': out += "\\r";  break;
        case '\\': out += "\\\\"; break;
        default:   out += c;      break;
        }
    }
    return out;
}

/* Block 6b: machine-readable output. Format version 1, tab-separated:
 *   #key <TAB> value      header lines
 *   E <TAB> ext <TAB> count <TAB> bytes
 *   F <TAB> bytes <TAB> ext <TAB> relative_path
 * Raw byte counts, every file listed, same ordering as the text report.
 */
static void print_tsv(const ScanResults& results, const fs::path& root) {
    std::error_code ec;
    fs::path abs = fs::absolute(root, ec);
    if (ec) {
        abs = root;
    }
    std::string root_text = abs.lexically_normal().string();
    if (root_text.size() > 1 && root_text.back() == '/') {
        root_text.pop_back();    /* "/a/b/" and "/a/b" are the same root */
    }

    std::cout << "#vflow-scan\t1\n";
    std::cout << "#root\t" << escape_tsv(root_text) << '\n';
    std::cout << "#total_files\t" << results.total_files << '\n';
    std::cout << "#total_bytes\t" << results.total_bytes << '\n';

    for (const auto& e : sorted_exts(results)) {
        std::cout << "E\t" << escape_tsv(e.first) << '\t'
                  << e.second.count << '\t' << e.second.total_bytes << '\n';
    }
    for (const FileRecord* f : sorted_files(results)) {
        std::cout << "F\t" << f->total_bytes << '\t' << escape_tsv(f->ext)
                  << '\t' << escape_tsv(f->rel_path.generic_string()) << '\n';
    }
}

/* Parse a whole string as an int; false on garbage or trailing characters */
static bool parse_int(const char* text, int& out) {
    const std::string_view s(text);
    const char* last = s.data() + s.size();
    const auto [ptr, ec] = std::from_chars(s.data(), last, out);
    return ec == std::errc() && ptr == last;
}

/* Blocks 5+6: scanner [--tsv] <directory> [max_depth] [top_n] */
int main(int argc, char* argv[]) {
    try {
        /* split the command line into the --tsv flag and positional args */
        bool tsv = false;
        std::vector<const char*> args;
        for (int i = 1; i < argc; ++i) {
            const std::string a = argv[i];
            if (a == "--tsv") {
                tsv = true;
            } else if (a.starts_with("--")) {
                std::cerr << "error: unknown option: " << a << '\n';
                return 2;
            } else {
                args.push_back(argv[i]);
            }
        }

        if (args.empty() || args.size() > 3) {
            std::cerr << "usage: scanner [--tsv] <directory> [max_depth] [top_n]\n"
                         "  --tsv:     machine-readable output (all files, top_n ignored)\n"
                         "  max_depth: -1 = unlimited, 0 = direct children (default 2)\n"
                         "  top_n:     rows per section (default 10)\n";
            return 2;
        }

        int max_depth = 2;
        int top_n = 10;
        if (args.size() >= 2 && !parse_int(args[1], max_depth)) {
            std::cerr << "error: max_depth must be an integer\n";
            return 2;
        }
        if (args.size() >= 3 && (!parse_int(args[2], top_n) || top_n < 0)) {
            std::cerr << "error: top_n must be a non-negative integer\n";
            return 2;
        }

        const fs::path root = args[0];
        std::error_code ec;
        if (!fs::is_directory(root, ec)) {
            std::cerr << "error: not a readable directory: " << root.string() << '\n';
            return 1;
        }

        const ScanResults results = scan_directory(root, max_depth);
        if (tsv) {
            print_tsv(results, root);
        } else {
            print_report(results, static_cast<std::size_t>(top_n));
        }
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "error: " << e.what() << '\n';
        return 1;
    }
}
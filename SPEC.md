# Ventavere-Flow Engineering Spec & Multi-Agent Contract

Date: 2026-12-28
Host: Ventavere (Framework Laptop 13, AMD Ryzen AI 7 350, Radeon 860M, NPU Krackan 1 `aie2p`, 30 GiB RAM / 0B swap, 915G NVMe, NixOS 26.05)
Inference Server: Lemonade `2026.45.3` (`http://127.0.0.1:13305/api/v1`, `max_models.llm = 1`, telemetry off)
Toolchain: `g++ 15.3.0` (C++23, zero external libraries required for Stage 0/1)

---

## 1. Collaboration Model (Blueprint -> Block -> Review)

- **Owner / Architect (User):** Defines blueprints, data structures, invariants, acceptance criteria, and gives final sign-off.
- **Builder (Antigravity):** Implements one bounded block at a time strictly against this spec. Does not rewrite unrelated code or skip ahead.
- **Reviewer (Claude Code):** Independently reviews each implemented block against this spec for correctness, edge cases, UB/safety, and performance. Also owns the separate `WebAssembly-portfolio-website` track so it does not compete with `ventavere-flow`.

### Operating Rules for Both Agents
1. **One block per pass.** Do not bundle multiple unrelated modules into a single change.
2. **ASCII only.** No decorative emojis in code, comments, docs, or reports.
3. **Read-only storage guarantee.** Storage organization never moves, renames, or deletes files automatically.
4. **No silent config/system edits.** Do not touch `/etc/nixos/configuration.nix`, Ollama, or downloaded model files without explicit user approval.
5. **Respect hardware limits.** `max_models.llm = 1` on Lemonade; batch by tier rather than ping-ponging models. Keep system prompts byte-for-byte stable at the front to hit FLM's 4 GiB / 8-slot `flm_prefix_cache`.

---

## 2. Current Repository State (`/home/ventavere/Projects/ventavere-flow/`)

- `vflow.py` -- Working stdlib-only Python 3.13 reference CLI (`status`, `unload`, `summarize`, `code`, `organize --scan-only`).
- `config.json` -- Lists `default_model: "llama3.2-3b-FLM"` (updated to the all-American trio). Contains the canonical `ignore_dirs` list.
- `VENTAVERE_AI_PLAN.md` -- Model pool & orchestration plan (`llama3.2-3b-FLM`, `gemma4-it-12b-FLM`, `gpt-oss-20b-FLM`).
- `scanner.cpp` -- C++23 zero-dependency read-only directory scanner. Blocks 1-6 implemented and accepted by the owner (Block 6 `--tsv` accepted 2026-12-29):
  - 14 headers: the original 13 (`iostream`, `cstdint`, `string`, `vector`, `algorithm`, `filesystem`, `unordered_map`, `unordered_set`, `system_error`, `array`, `bit`, `cctype`, `format`) plus `charconv` (safe integer parsing with `std::from_chars`).
  - `FileRecord`, `ExtStats`, and `ScanResults` structs; `format_bytes` is loop-free O(1) using `std::bit_width`.
  - Symlinks are skipped entirely (no loop or root-escape risk). The scan root itself is never checked against the ignore list.
  - `sorted_exts` and `sorted_files` are shared by the text report and the TSV output, so ordering exists in one place.

---

## 3. Active Block Specs: `scanner.cpp`

Compile command (must build cleanly with zero warnings):
```bash
g++ -std=c++23 -O2 -Wall -Wextra -Wpedantic \
  /home/ventavere/Projects/ventavere-flow/scanner.cpp \
  -o /home/ventavere/Projects/ventavere-flow/scanner
```

### Block 1: `normalize_ext(const fs::path& p)`
- **Input:** `const fs::path& p`
- **Output:** Lowercase extension string including leading dot (e.g. `".cpp"`), or `"(no ext)"` if empty.
- **Invariants:**
  - Must cast `char` to `unsigned char` before calling `std::tolower` (avoid UB on negative signed `char`).
  - Must not throw on unusual filenames.

### Block 2: `should_ignore_dir(const fs::path& dir_path, const std::unordered_set<std::string>& ignore_names)`
- **Input:** Candidate directory path and ignore set.
- **Output:** `true` if directory should be skipped without descending (`it.disable_recursion_pending()`).
- **Default ignore set (must match `config.json` safety boundary):**
  - `.git`, `.hg`, `.svn`, `__pycache__`, `node_modules`, `.venv`, `venv`, `target`, `build`, `dist`, `.cache`, `.nix-profile`, `.ssh`, `.gnupg`, `.pki`, `.claude`, `.gemini`, plus path-suffix check for `.local/share/Trash`.
- **Invariants:** Never descend into ignored/sensitive directories.

### Block 3: `scan_directory(const fs::path& root, int max_depth)`
- **Input:** Root directory path and maximum recursion depth (`max_depth < 0` means unlimited; `0` means direct children only).
- **Output:** `ScanResults` containing totals, per-extension aggregates (`by_ext`), and `files`.
- **Invariants:**
  - Use `fs::recursive_directory_iterator` with `fs::directory_options::skip_permission_denied` and an `std::error_code` (`it.increment(ec)`), never throwing on unreadable entries.
  - Check `it.depth()` against `max_depth` and call `it.disable_recursion_pending()` when descending further would exceed `max_depth` or enter an ignored directory.
  - Do not follow symlinks into loops (`is_regular_file(ec)` without symlink following, or verify `!it->is_symlink(ec)`).
  - Read `file_size(ec)` safely; skip entries returning an error.
  - Store paths relative to `root` (`fs::relative` or `lexically_relative` without throwing).
  - Read-only: zero filesystem writes.

### Block 4: `print_report(const ScanResults& results, std::size_t top_n)`
- **Input:** Completed `ScanResults` and count of top entries to show (e.g. default `10`).
- **Output:** Concise, deterministic ASCII summary to `stdout`:
  - Total files and formatted total size (`format_bytes`).
  - Top extensions sorted by `total_bytes` descending (count + size).
  - Top largest files sorted by `total_bytes` descending (`format_bytes` + relative path).
- **Invariants:** Do not mutate the caller's `results` unless intentionally passed by value; sort copies or index/pointer vectors.

### Block 5: `main(int argc, char* argv[])`
- **CLI contract:**
  - `scanner [--tsv] <directory> [max_depth] [top_n]`
  - Default `max_depth = 2` (decided); default `top_n = 10`.
- **Validation:**
  - Validate `argc`, validate root exists and is a directory (`fs::exists`/`fs::is_directory` with `std::error_code`).
  - Return non-zero exit code with clear message on invalid arguments/paths.
  - No exceptions escaping `main`.

### Block 6: `--tsv` machine-readable output (format version 1)
- **Purpose:** the output contract the Frontend (Python), the TUI, and the data sorter consume. TSV for scanner data; JSON is reserved for the Lemonade client.
- **Flag:** `--tsv` may appear anywhere on the command line. Unknown `--` options exit `2`.
- **Format:** tab-separated, one record per line, data on stdout, errors only on stderr:
  ```
  #vflow-scan<TAB>1
  #root<TAB>/absolute/path/of/scan/root
  #total_files<TAB>N
  #total_bytes<TAB>N
  E<TAB>ext<TAB>count<TAB>bytes
  F<TAB>bytes<TAB>ext<TAB>relative/path
  ```
- **Rules:**
  - Raw byte counts only (never `KiB`/`MiB` strings).
  - Every file is listed; `top_n` is accepted but ignored in this mode.
  - Ordering matches the text report: bytes descending, ties broken by extension (E rows) or relative path (F rows) ascending.
  - Fields are escaped so one record is always one line: tab -> `\t`, newline -> `\n`, carriage return -> `\r`, backslash -> `\\`.
  - Any change to columns or meaning must bump the version number on the `#vflow-scan` line.
- **Invariants:** header `#total_files` and `#total_bytes` equal the sums over the `F` rows and over the `E` rows.

### Acceptance Test (After Blocks 1-6)
```bash
/home/ventavere/Projects/ventavere-flow/scanner ~/Downloads 2
```
- Exits `0`.
- Does not hang on symlinks or permission errors.
- Does not print entries under `.ssh`, `.gnupg`, `.pki`, `.claude`, `.gemini`, or `.cache`.
- Output matches reasonable counts/sizes compared to `vflow.py organize --scan-only`.
- `scanner --tsv ~/Downloads 2` exits `0`; every non-header line has 4 tab-separated fields; the header totals equal the sums over the `F` rows and the `E` rows; two consecutive runs are byte-identical.

---

## 3b. Active Module Spec: `hwcheck.cpp` (separate tool)

Compile (zero warnings required):
```bash
g++ -std=c++23 -O2 -Wall -Wextra -Wpedantic \
  /home/ventavere/Projects/ventavere-flow/hwcheck.cpp \
  -o /home/ventavere/Projects/ventavere-flow/hwcheck
```

- **CLI:** `hwcheck [--tsv] [--min-ram-gb N] [--max-root-pct N] [--path P ...]`. Defaults: `4.0` GiB (same as the Python guard) and `50` percent (Laws, Article III). Thresholds are flags for now; the Frontend will pass values from `config.json` later, so `hwcheck` needs no JSON reader.
- **Exit codes:** `0` within limits, `1` a limit is violated, `2` usage or read error. The Frontend decides whether `1` blocks a run (the Python guard only warns).
- **RAM:** `MemTotal` and `MemAvailable` from `/proc/meminfo` (KiB, converted to bytes).
- **Disk:** `std::filesystem::space()` on `/` and `/home`, plus any extra `--path P` (repeatable; reported but never limited; duplicates ignored; value may not be empty or contain tab/newline). A path on the same filesystem as an earlier one is marked with the earlier path (`st_dev` comparison). Used percent uses the `df` formula, `used / (used + available)`. Note: on Ventavere `/` and `/home` are the same filesystem, so both rows match and the 50 percent rule covers the whole disk.
- **NPU:** informational line only, never a warning: whether `/dev/accel/accel0` exists and is readable and writable by the current user.
- **Reason codes (in this order):** `ram_below_guard` (`MemAvailable < min_ram_gb`), `root_over_limit` (`/` readable and used percent greater than the limit), `disk_unreadable:<path>` (one per unreadable disk). `/home` has no usage limit.
- **TSV output (format version 1):**
  ```
  #vflow-hw<TAB>1
  mem_total_bytes<TAB>N
  mem_available_bytes<TAB>N
  disk<TAB>/path<TAB>capacity_bytes<TAB>free_bytes<TAB>used_pct<TAB>same_fs_as   (only when readable; one decimal; same_fs_as = earlier path on the same filesystem, or -)
  npu<TAB>/dev/accel/accel0<TAB>present(yes|no)<TAB>accessible(yes|no)
  status<TAB>OK|WARN
  warn<TAB>reason_code                                            (one per warning)
  ```
- **Implementation:** complete. Owner chose the hybrid decisions: flags with compiled-in defaults (config values are passed in by the Frontend), `--path` extras on top of the fixed `/` and `/home`, and one informational NPU check.
- **Acceptance:** `--min-ram-gb 9999` yields `WARN` with `ram_below_guard` and exit `1`; `--max-root-pct 1` yields `root_over_limit` and exit `1`; both flags together list the warnings in spec order; default run exits `0` with `status OK`.

## 4. Next Planned Stage (Not Active Yet)

Do not implement until `scanner.cpp` Blocks 1-5 are built, reviewed, and accepted:
- Zero-dependency POSIX loopback HTTP/1.1 client targeting `127.0.0.1:13305`:
  - `GET /api/v1/health`
  - `GET /api/v1/models`
  - `POST /api/v1/chat/completions`
- Telemetry logging per run: `prefill_speed_tps`, `decoding_speed_tps`, `flm_prefix_cache.lookup`, `prompt_tokens_details.cached_tokens`, and `/proc/meminfo` `MemAvailable`.
- `gpt-oss-20b-FLM` note: use `max_tokens` >= `1024-2048` because internal reasoning tokens consume `completion_tokens` budget (160 tokens previously left `content` empty).

---

## 5. Review Checklist for Claude Code

When reviewing a block submitted for `scanner.cpp`:
1. Does it strictly satisfy the block contract without adding unrequested scope?
2. Any undefined behavior (signed `char` in `<cctype>`, dangling views/references, iterator invalidation)?
3. Any exception paths or symlink-loop hazards during traversal?
4. Are all sensitive directories blocked before descending?
5. Does it compile cleanly under `g++ -std=c++23 -O2 -Wall -Wextra -Wpedantic`?
6. Is there a simpler or cleaner C++23 idiom without hurting readability or performance?

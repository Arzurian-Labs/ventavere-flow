# ventavere-flow

Lightweight, zero-dependency local workflow CLI built exclusively for **Ventavere**
(Framework Laptop 13, AMD Ryzen AI 7 350, NPU Krackan 1, NixOS 26.05).

It talks only to the already-running **Lemonade Server** (`http://localhost:13305/api/v1`)
using already-downloaded `*-FLM` NPU models. No new downloads, no Docker, no heavy Python
frameworks, and no destructive file operations.

## Design Choices

- **Single default LLM (`llama3.2-3b-FLM`, 2.70 GB):** Avoids unload/reload churn since
  Lemonade is configured with `max_models.llm = 1`. Keeps active memory well below
  Ventavere's 30 GiB RAM (0B swap).
- **Available overrides via `--model`:**
  - `gemma4-it-12b-FLM` (9.40 GB) -- mid tier, general use and reasoning
  - `gpt-oss-20b-FLM` (14.00 GB) -- heavy coder (set `max_tokens` >= 1024)
  - `gemma4-it-e2b-FLM` (6.00 GB) -- alternate general-purpose model
  - `gemma4e-flash-e2b-FLM` (6.00 GB) -- alternate fast Gemma 4 variant
- **Read-only safety:** `organize` never moves, renames, or deletes files. `code` never
  edits source files directly. `--out` refuses to overwrite existing files without `--force`.
- **Ollama untouched:** Existing Ollama models stay available for your manual testing.

## Usage

Make executable once (or run with `python3 vflow.py`):

```bash
chmod +x /home/ventavere/Projects/ventavere-flow/vflow.py
```

### 1. Check server, RAM, and available FLM models

```bash
./vflow.py status
```

### 2. Note / File Summarization

```bash
./vflow.py summarize ~/Senior_Project_Global_Factors.md
./vflow.py summarize ~/Documents/notes --out ~/Documents/notes_summary.md
```

### 3. Coding Advisor and Helper

```bash
./vflow.py code "How can I simplify this loop?" --file path/to/file.py --mode advise
./vflow.py code "Check for edge cases" --file path/to/file.py --mode review
./vflow.py code "Walk through the data flow" --file path/to/file.py --mode explain
./vflow.py code "Propose a minimal fix for empty input" --file path/to/file.py --mode patch
```

### 4. Storage Organization (read-only)

```bash
# Instant local scan only (zero LLM / NPU load)
./vflow.py organize ~/Downloads --scan-only

# Full NPU-assisted organization plan
./vflow.py organize ~/Downloads --depth 2 --out ~/Downloads_plan.md
```

### 5. Unload active model to reclaim RAM

```bash
./vflow.py unload
```

### 6. C++ Scanner (read-only, zero dependencies)

Build (no output means zero warnings):

```bash
g++ -std=c++23 -O2 -Wall -Wextra -Wpedantic \
  /home/ventavere/Projects/ventavere-flow/scanner.cpp \
  -o /home/ventavere/Projects/ventavere-flow/scanner
```

Run:

```bash
./scanner ~/Downloads 2           # human report: depth 2, top 10
./scanner ~/Downloads -1 5        # unlimited depth, top 5
./scanner --tsv ~/Downloads 2     # machine-readable TSV (all files)
```

The scanner skips symlinks and never enters `.git`, `.ssh`, `.gnupg`, `.cache`,
`node_modules`, and the other directories listed in `config.json`. The TSV format
is documented in `SPEC.md` (Block 6).

### 7. C++ Hardware Check (read-only)

Reports RAM, disk, and NPU-device status and flags limit violations.

```bash
g++ -std=c++23 -O2 -Wall -Wextra -Wpedantic \
  /home/ventavere/Projects/ventavere-flow/hwcheck.cpp \
  -o /home/ventavere/Projects/ventavere-flow/hwcheck

./hwcheck                              # human report
./hwcheck --tsv                        # machine-readable (see SPEC.md 3b)
./hwcheck --min-ram-gb 8 --max-root-pct 40 --path /tmp
```

Exit codes: `0` within limits, `1` a limit is violated, `2` usage or read error.

## Optional Shell Alias

Add to your shell config if you want `vflow` available anywhere:

```bash
alias vflow='python3 /home/ventavere/Projects/ventavere-flow/vflow.py'
```

## AI Disclosure

This project is built with the assistance of AI tools. Architecture, specifications, and final decisions remain the author's.

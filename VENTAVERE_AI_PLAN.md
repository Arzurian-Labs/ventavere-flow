# Ventavere Local AI Orchestration Plan

Saved: 2026-12-21
Host: **Ventavere** (Framework Laptop 13, AMD Ryzen AI 7 350 w/ Radeon 860M, NPU Krackan 1 `aie2p`, 30 GiB RAM / 0B swap, 915G NVMe ~688G free, NixOS 26.05)
Inference Server: **Lemonade `2026.45.3`** (`http://localhost:13305/api/v1`, WebSocket `9000`, `max_models.llm = 1`, telemetry off)
Companion Node: **Xionia** (NVIDIA Jetson AGX Orin 64GB Developer Kit) -- dedicated to **Nemotron**

---

## 1. Finalized All-American NPU Model Trio (FLM Only)

| Role | Model ID | Origin | Disk Size | Status |
| :--- | :--- | :--- | :--- | :--- |
| **Layer 0: Deterministic** | Native C++ binary (`scanner`, parsers) | Local | ~1 MB | In progress (`scanner.cpp`) |
| **Worker (Fast)** | `llama3.2-3b-FLM` | Meta (US) | 2.70 GB | Already downloaded |
| **Mid / General & Reasoning** | `gemma4-it-12b-FLM` | Google (US) | 9.40 GB | Downloaded (2026-12-23); 256K ctx, vision/audio/reasoning/tool-calling |
| **Heavy Coder** | `gpt-oss-20b-FLM` | OpenAI (US) | 14.00 GB | Downloaded & installed in FLM (2026-12-24); labels: `reasoning`, `chat` |
| **Optional Helper** | `embed-gemma-300m-FLM` | Google (US) | 0.62 GB | Separate `embedding` slot (does not evict LLM) |

- **Total SSD footprint (trio):** **26.10 GB** (26.72 GB with optional embeddings helper).
- **Peak RAM:** Models never stack (`max_models.llm = 1`). Peak is the single active model (~14-16 GB for `gpt-oss-20b-FLM`).
- **Excluded from Ventavere:** `qwen*`, `deepseek*`, `GLM*` (policy/supply-chain preference) and `nemotron*` (assigned to Xionia).

---

## 2. Core Workflows

1. **Note / File Summarization** -- Worker tier (`llama3.2-3b-FLM`) with deterministic C++ chunking.
2. **Coding Advisor & Helper** -- Mid tier (`gemma4-it-12b-FLM`) for everyday review/explanation; Heavy tier (`gpt-oss-20b-FLM`) for larger C++/SystemVerilog coding and refactors.
3. **Storage Organization** -- Strictly read-only C++ scanner (`scanner.cpp`) produces a compact manifest; Worker/Mid tier generates an itemized, review-before-executing move plan.

---

## 3. Orchestration Rules

- **Batch by stage, never ping-pong:** Because `max_models.llm = 1`, group tasks by tier so models do not repeatedly unload and reload mid-loop:
  1. Stage A (C++ deterministic): scan, filter, chunk, line-number (0 LLM tokens).
  2. Stage B (`llama3.2-3b-FLM`): summarize, organize, classify, queue escalations.
  3. Stage C (`gemma4-it-12b-FLM` or `gpt-oss-20b-FLM`): process escalated tasks in one batch, then unload if reclaiming RAM.
- **No heavy external stack:** Pure C++ (compiled with installed `g++ 15.3.0`) over loopback HTTP (`127.0.0.1:13305`). Optional Rust comparison later when on Wi-Fi.

---

## 4. Safety & Isolation Boundaries

- **Storage organization is read-only:** Never auto-move, rename, or delete files. Skip sensitive directories (`.ssh`, `.gnupg`, `.pki`, `.claude`, `.gemini`, `.cache`).
- **Ollama untouched:** Kept strictly for manual testing, not part of the active workflow.
- **Autonomous agent harnesses (OpenClaw / NemoClaw):** Restricted exclusively to disposable VMs with no host mounts to sensitive directories.
- **Config safety:** Never edit root-owned system files (`/etc/nixos/configuration.nix`) autonomously.

---

## 5. Current Status & Next Steps

- [x] Verified NPU health (`NPU Krackan 1`, `/dev/accel/accel0`, XRT `2.26.0`, `amdxdna 7.3.1`).
- [x] Working zero-dependency Python reference CLI: `vflow.py` + `config.json` + `README.md`.
- [x] Started C++ rewrite: `scanner.cpp` (3 structs defined + WIP `format_bytes`).
- [ ] Fix missing trailing `};` semicolons on the 3 structs in `scanner.cpp`.
- [ ] Implement `format_bytes`, `normalize_ext`, `should_ignore_dir`, `scan_directory`, and `print_report` in `scanner.cpp`.
- [ ] Add POSIX loopback HTTP client (`127.0.0.1:13305`) for `status` and `chat/completions`.
- [ ] On Wi-Fi: pull `gemma4-it-12b-FLM` and `gpt-oss-20b-FLM` (and optionally `embed-gemma-300m-FLM`), then update `config.json` to match.
- [ ] Optional NixOS item: consider enabling `zramSwap` for extra cushion when running `gpt-oss-20b-FLM`.

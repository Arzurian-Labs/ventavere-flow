#!/usr/bin/env python3
"""ventavere-flow: lightweight local NPU workflow CLI for Ventavere (Lemonade FLM).

Zero external dependencies (Python stdlib only).
Designed for AMD Ryzen AI 7 350 / NPU Krackan 1 via Lemonade (localhost:13305).
No destructive filesystem operations; storage organization is strictly read-only.
"""

from __future__ import annotations

import argparse
import json
import os
import subprocess
import sys
import urllib.error
import urllib.request
from collections import Counter, defaultdict
from datetime import datetime, timezone
from pathlib import Path
from typing import Any

BASE_DIR = Path(__file__).resolve().parent
DEFAULT_CONFIG_PATH = BASE_DIR / "config.json"


def load_config(path: Path = DEFAULT_CONFIG_PATH) -> dict[str, Any]:
    with path.open("r", encoding="utf-8") as f:
        return json.load(f)


def mem_available_gb() -> float | None:
    try:
        with open("/proc/meminfo", "r", encoding="utf-8") as f:
            for line in f:
                if line.startswith("MemAvailable:"):
                    kb = int(line.split()[1])
                    return kb / (1024.0 * 1024.0)
    except OSError:
        return None
    return None


def http_json(
    url: str,
    method: str = "GET",
    payload: dict[str, Any] | None = None,
    timeout: int = 30,
) -> dict[str, Any]:
    data = None
    headers = {"Accept": "application/json"}
    if payload is not None:
        data = json.dumps(payload).encode("utf-8")
        headers["Content-Type"] = "application/json"
    req = urllib.request.Request(url, data=data, headers=headers, method=method)
    with urllib.request.urlopen(req, timeout=timeout) as resp:
        return json.loads(resp.read().decode("utf-8"))


def check_ram_guard(cfg: dict[str, Any]) -> None:
    avail = mem_available_gb()
    min_gb = float(cfg.get("min_available_ram_gb", 4.0))
    if avail is not None and avail < min_gb:
        print(
            f"[WARN] Available RAM is {avail:.1f} GiB (below configured guard of {min_gb:.1f} GiB). "
            "Consider closing heavy apps or running `vflow.py unload` first.",
            file=sys.stderr,
        )


def resolve_model(cfg: dict[str, Any], requested: str | None) -> str:
    if requested:
        return requested
    return str(cfg["default_model"])


def chat_complete(
    cfg: dict[str, Any],
    model: str,
    system_prompt: str,
    user_prompt: str,
    max_tokens: int | None = None,
    temperature: float | None = None,
) -> str:
    check_ram_guard(cfg)
    base = cfg["lemonade_url"].rstrip("/")
    payload = {
        "model": model,
        "messages": [
            {"role": "system", "content": system_prompt},
            {"role": "user", "content": user_prompt},
        ],
        "temperature": cfg["temperature"] if temperature is None else temperature,
        "max_tokens": cfg["max_tokens"] if max_tokens is None else max_tokens,
        "stream": False,
    }
    try:
        resp = http_json(
            f"{base}/chat/completions",
            method="POST",
            payload=payload,
            timeout=int(cfg.get("timeout_seconds", 180)),
        )
    except urllib.error.HTTPError as e:
        body = e.read().decode("utf-8", errors="replace")
        raise RuntimeError(f"Lemonade API HTTP {e.code}: {body}") from e
    except urllib.error.URLError as e:
        raise RuntimeError(
            f"Could not reach Lemonade at {base}. Is lemond running? ({e.reason})"
        ) from e

    choices = resp.get("choices") or []
    if not choices:
        raise RuntimeError(f"Unexpected empty response from Lemonade: {resp}")
    content = choices[0].get("message", {}).get("content", "")
    return content.strip()


def format_bytes(num_bytes: int) -> str:
    size = float(num_bytes)
    for unit in ("B", "KiB", "MiB", "GiB", "TiB"):
        if size < 1024.0 or unit == "TiB":
            return f"{size:.1f} {unit}" if unit != "B" else f"{int(size)} B"
        size /= 1024.0
    return f"{num_bytes} B"


def safe_write(path: Path, text: str, force: bool = False) -> None:
    if path.exists() and not force:
        raise FileExistsError(
            f"Refusing to overwrite existing file: {path} (pass --force to overwrite)."
        )
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(text + ("\n" if not text.endswith("\n") else ""), encoding="utf-8")


def read_text_file(path: Path, max_bytes: int) -> tuple[str, bool]:
    raw = path.read_bytes()
    truncated = len(raw) > max_bytes
    if truncated:
        raw = raw[:max_bytes]
    text = raw.decode("utf-8", errors="replace")
    return text, truncated


def chunk_text(text: str, chunk_chars: int) -> list[str]:
    if len(text) <= chunk_chars:
        return [text]
    chunks: list[str] = []
    start = 0
    length = len(text)
    while start < length:
        end = min(start + chunk_chars, length)
        if end < length:
            nl = text.rfind("\n", start + chunk_chars // 2, end)
            if nl != -1:
                end = nl + 1
        chunks.append(text[start:end])
        start = end
    return chunks


# ---------------------------------------------------------------------------
# Subcommand: status
# ---------------------------------------------------------------------------

def cmd_status(args: argparse.Namespace, cfg: dict[str, Any]) -> int:
    base = cfg["lemonade_url"].rstrip("/")
    avail = mem_available_gb()
    print(f"Endpoint:      {base}")
    print(f"Default model: {cfg['default_model']}")
    if avail is not None:
        print(f"RAM available: {avail:.1f} GiB")

    try:
        health = http_json(f"{base}/health", timeout=10)
    except Exception as e:
        print(f"Server status: UNREACHABLE ({e})")
        return 1

    print(f"Server status: {health.get('status', 'unknown')} (v{health.get('version', '?')})")
    print(f"Loaded model:  {health.get('model_loaded') or 'none'}")
    print(f"Max LLM slots: {health.get('max_models', {}).get('llm', '?')}")
    print(f"Telemetry:     {'enabled' if health.get('telemetry', {}).get('enabled') else 'disabled'}")

    try:
        models_resp = http_json(f"{base}/models", timeout=10)
        flm_models = [
            m for m in models_resp.get("data", [])
            if m.get("downloaded") and m.get("recipe") == "flm"
        ]
        if flm_models:
            print("\nDownloaded FLM (NPU) models:")
            for m in sorted(flm_models, key=lambda x: x["id"]):
                marker = " [default]" if m["id"] == cfg["default_model"] else ""
                print(f"  - {m['id']} ({m.get('size', '?')} GB){marker}")
    except Exception as e:
        print(f"[WARN] Could not list models: {e}", file=sys.stderr)

    return 0


# ---------------------------------------------------------------------------
# Subcommand: unload
# ---------------------------------------------------------------------------

def cmd_unload(args: argparse.Namespace, cfg: dict[str, Any]) -> int:
    cmd = ["lemonade", "unload"]
    if args.model:
        cmd.append(args.model)
    try:
        proc = subprocess.run(cmd, check=False, capture_output=True, text=True)
    except FileNotFoundError:
        print("Error: `lemonade` CLI not found in PATH.", file=sys.stderr)
        return 1
    if proc.stdout:
        print(proc.stdout.strip())
    if proc.stderr:
        print(proc.stderr.strip(), file=sys.stderr)
    return proc.returncode


# ---------------------------------------------------------------------------
# Subcommand: summarize
# ---------------------------------------------------------------------------

SUMMARIZE_SYSTEM = (
    "You are a concise technical note summarizer running locally on Ventavere. "
    "Produce plain Markdown with no emojis. Structure output with these headings:\n"
    "## Summary\n## Key Points\n## Action Items / Open Questions\n"
    "Stay strictly faithful to the provided text; do not invent facts."
)


def collect_summary_targets(target: Path, cfg: dict[str, Any]) -> list[Path]:
    if target.is_file():
        return [target]
    allowed = {ext.lower() for ext in cfg.get("text_extensions", [])}
    ignore = set(cfg.get("ignore_dirs", []))
    files: list[Path] = []
    for root, dirs, names in os.walk(target):
        dirs[:] = sorted(d for d in dirs if d not in ignore)
        for name in sorted(names):
            p = Path(root) / name
            if p.suffix.lower() in allowed:
                files.append(p)
    return files


def cmd_summarize(args: argparse.Namespace, cfg: dict[str, Any]) -> int:
    target = Path(args.path).expanduser().resolve()
    if not target.exists():
        print(f"Error: path does not exist: {target}", file=sys.stderr)
        return 1

    model = resolve_model(cfg, args.model)
    max_bytes = int(cfg.get("max_file_bytes", 262144))
    chunk_chars = int(args.max_chars or cfg.get("chunk_chars", 9000))

    files = collect_summary_targets(target, cfg)
    if not files:
        print(f"No readable text files found under: {target}", file=sys.stderr)
        return 1

    if len(files) > 20 and not args.yes:
        print(
            f"Error: {len(files)} files matched under {target}. "
            "Pass --yes to confirm summarizing all of them, or target a narrower path.",
            file=sys.stderr,
        )
        return 1

    outputs: list[str] = []
    for path in files:
        text, truncated = read_text_file(path, max_bytes=max_bytes)
        note = " (truncated at max_file_bytes)" if truncated else ""
        chunks = chunk_text(text, chunk_chars)

        if len(chunks) == 1:
            prompt = f"File: {path.name}{note}\n\n{chunks[0]}"
            summary = chat_complete(cfg, model, SUMMARIZE_SYSTEM, prompt)
        else:
            partials: list[str] = []
            for idx, ch in enumerate(chunks, start=1):
                p_prompt = (
                    f"File: {path.name} (part {idx}/{len(chunks)}{note})\n"
                    "Extract key facts, decisions, and action items briefly:\n\n" + ch
                )
                partials.append(
                    f"### Part {idx}\n" + chat_complete(cfg, model, SUMMARIZE_SYSTEM, p_prompt, max_tokens=500)
                )
            merge_prompt = (
                f"Merge these partial summaries of {path.name} into one concise final summary:\n\n"
                + "\n\n".join(partials)
            )
            summary = chat_complete(cfg, model, SUMMARIZE_SYSTEM, merge_prompt)

        header = f"# {path.name}\n\nSource: `{path}` | Model: `{model}`{note}\n\n"
        outputs.append(header + summary)

    final_text = "\n\n---\n\n".join(outputs)
    if args.out:
        out_path = Path(args.out).expanduser().resolve()
        safe_write(out_path, final_text, force=args.force)
        print(f"Wrote summary to {out_path}")
    else:
        print(final_text)
    return 0


# ---------------------------------------------------------------------------
# Subcommand: code
# ---------------------------------------------------------------------------

CODE_MODES = {
    "advise": (
        "Provide concise, practical engineering advice. Prioritize correctness, "
        "simplicity, and low resource overhead. Output plain Markdown, no emojis."
    ),
    "review": (
        "Review the provided code for bugs, edge cases, clarity, and maintainability. "
        "Cite line numbers where applicable. Output plain Markdown, no emojis."
    ),
    "explain": (
        "Explain clearly how the provided code works, its data flow, and any subtle "
        "assumptions or caveats. Output plain Markdown, no emojis."
    ),
    "patch": (
        "Propose a minimal, focused change (preferably as a unified diff or small snippet) "
        "and briefly explain why. Do not rewrite unrelated code. Output plain Markdown, no emojis."
    ),
}


def format_file_context(paths: list[str], max_bytes: int) -> str:
    sections: list[str] = []
    for raw in paths:
        p = Path(raw).expanduser().resolve()
        if not p.is_file():
            raise FileNotFoundError(f"Context file not found: {p}")
        text, truncated = read_text_file(p, max_bytes=max_bytes)
        numbered = "\n".join(f"{i:4d}: {line}" for i, line in enumerate(text.splitlines(), start=1))
        note = " [TRUNCATED]" if truncated else ""
        sections.append(f"=== FILE: {p}{note} ===\n{numbered}")
    return "\n\n".join(sections)


def cmd_code(args: argparse.Namespace, cfg: dict[str, Any]) -> int:
    model = resolve_model(cfg, args.model)
    max_bytes = int(cfg.get("max_file_bytes", 262144))
    system_prompt = (
        "You are a tactical Coding Advisor and Helper running locally on Ventavere "
        "(Framework Laptop 13, NixOS 26.05). Never claim to have modified files on disk. "
        + CODE_MODES[args.mode]
    )

    parts = [f"Task ({args.mode}): {args.prompt}"]
    if args.file:
        ctx = format_file_context(args.file, max_bytes=max_bytes)
        parts.append("\n" + ctx)

    answer = chat_complete(cfg, model, system_prompt, "\n".join(parts))
    if args.out:
        out_path = Path(args.out).expanduser().resolve()
        safe_write(out_path, answer, force=args.force)
        print(f"Wrote coding response to {out_path}")
    else:
        print(answer)
    return 0


# ---------------------------------------------------------------------------
# Subcommand: organize (strictly read-only scanner + move plan)
# ---------------------------------------------------------------------------

ORGANIZE_SYSTEM = (
    "You are a careful Storage Organization planner running locally on Ventavere. "
    "You are strictly read-only: NEVER suggest unvetted `rm`, `dd`, or destructive wipes. "
    "Propose reversible moves only, organized cleanly by purpose. Output plain Markdown "
    "with no emojis using these headings:\n"
    "## Current Overview\n## Proposed Directory Structure\n"
    "## Itemized Move Plan (Review Before Executing)\n## Cleanup Candidates (Confirm Only)"
)


def scan_directory(
    target: Path,
    cfg: dict[str, Any],
    max_depth: int,
    max_files: int,
) -> dict[str, Any]:
    ignore = set(cfg.get("ignore_dirs", []))
    ext_counts: Counter[str] = Counter()
    ext_sizes: defaultdict[str, int] = defaultdict(int)
    name_locations: defaultdict[str, list[str]] = defaultdict(list)
    entries: list[dict[str, Any]] = []
    total_size = 0
    total_files = 0
    skipped_limit = False

    base_parts = len(target.parts)
    for root, dirs, names in os.walk(target):
        root_path = Path(root)
        depth = len(root_path.parts) - base_parts
        if depth >= max_depth:
            dirs[:] = []
        else:
            dirs[:] = sorted(d for d in dirs if d not in ignore)

        for name in sorted(names):
            p = root_path / name
            if p.is_symlink():
                continue
            try:
                st = p.stat()
            except OSError:
                continue
            rel = str(p.relative_to(target))
            ext = p.suffix.lower() or "(no ext)"
            ext_counts[ext] += 1
            ext_sizes[ext] += st.st_size
            total_size += st.st_size
            total_files += 1
            name_locations[name.lower()].append(rel)

            if len(entries) < max_files:
                mtime = datetime.fromtimestamp(st.st_mtime, tz=timezone.utc).strftime("%Y-%m-%d")
                entries.append(
                    {"path": rel, "size": st.st_size, "ext": ext, "modified": mtime}
                )
            else:
                skipped_limit = True

    largest = sorted(entries, key=lambda x: x["size"], reverse=True)[:15]
    dup_names = {k: v for k, v in name_locations.items() if len(v) > 1}
    top_exts = sorted(ext_sizes.items(), key=lambda x: x[1], reverse=True)[:15]

    return {
        "target": str(target),
        "total_files": total_files,
        "total_size": total_size,
        "truncated_listing": skipped_limit,
        "top_extensions": [
            {"ext": ext, "count": ext_counts[ext], "size": sz} for ext, sz in top_exts
        ],
        "largest_files": largest,
        "duplicate_filenames": dict(list(dup_names.items())[:20]),
        "sample_files": entries[:120],
    }


def render_scan_summary(scan: dict[str, Any]) -> str:
    lines = [
        f"Target: {scan['target']}",
        f"Total files scanned: {scan['total_files']} ({format_bytes(scan['total_size'])})",
        "",
        "Top extensions by size:",
    ]
    for item in scan["top_extensions"]:
        lines.append(f"  - {item['ext']}: {item['count']} files, {format_bytes(item['size'])}")

    lines.append("\nLargest files:")
    for f in scan["largest_files"]:
        lines.append(f"  - {f['path']} ({format_bytes(f['size'])}, modified {f['modified']})")

    if scan["duplicate_filenames"]:
        lines.append("\nPotential duplicate filenames:")
        for name, locs in scan["duplicate_filenames"].items():
            lines.append(f"  - {name}: {', '.join(locs[:5])}")

    lines.append("\nFile listing (sample):")
    for f in scan["sample_files"]:
        lines.append(f"  - {f['path']} ({format_bytes(f['size'])}, {f['modified']})")
    if scan["truncated_listing"]:
        lines.append("  ... (listing truncated to keep NPU context small)")
    return "\n".join(lines)


def cmd_organize(args: argparse.Namespace, cfg: dict[str, Any]) -> int:
    target = Path(args.dir).expanduser().resolve()
    if not target.is_dir():
        print(f"Error: directory does not exist: {target}", file=sys.stderr)
        return 1

    model = resolve_model(cfg, args.model)
    scan = scan_directory(target, cfg, max_depth=args.depth, max_files=args.max_files)
    manifest = render_scan_summary(scan)

    if args.scan_only:
        out_text = manifest
    else:
        prompt = (
            "Analyze this read-only directory scan and propose a practical, low-friction "
            "organization plan. Do NOT include any deletion commands; mark potential "
            "removals as confirm-only review items.\n\n" + manifest
        )
        plan = chat_complete(cfg, model, ORGANIZE_SYSTEM, prompt, max_tokens=1400)
        out_text = (
            f"# Storage Organization Plan: {target.name}\n\n"
            f"Target: `{target}` | Files scanned: {scan['total_files']} "
            f"({format_bytes(scan['total_size'])}) | Model: `{model}`\n"
            "Mode: READ-ONLY (no files were moved or deleted)\n\n"
            + plan
        )

    if args.out:
        out_path = Path(args.out).expanduser().resolve()
        safe_write(out_path, out_text, force=args.force)
        print(f"Wrote organization plan to {out_path}")
    else:
        print(out_text)
    return 0


# ---------------------------------------------------------------------------
# CLI parser
# ---------------------------------------------------------------------------

def build_parser() -> argparse.ArgumentParser:
    p = argparse.ArgumentParser(
        prog="vflow",
        description="Lightweight local NPU workflow CLI for Ventavere (Lemonade FLM).",
    )
    p.add_argument("--config", type=Path, default=DEFAULT_CONFIG_PATH, help="Path to config.json")
    sub = p.add_subparsers(dest="command", required=True)

    sp_status = sub.add_parser("status", help="Check Lemonade server, RAM, and FLM models.")
    sp_status.set_defaults(func=cmd_status)

    sp_unload = sub.add_parser("unload", help="Unload active model(s) from Lemonade to free RAM.")
    sp_unload.add_argument("model", nargs="?", help="Optional specific model ID to unload.")
    sp_unload.set_defaults(func=cmd_unload)

    sp_sum = sub.add_parser("summarize", help="Summarize a note, file, or directory of text files.")
    sp_sum.add_argument("path", help="File or directory to summarize.")
    sp_sum.add_argument("--model", help="Override default FLM model ID.")
    sp_sum.add_argument("--max-chars", type=int, help="Override chunk size in characters.")
    sp_sum.add_argument("--out", help="Write Markdown output to this path.")
    sp_sum.add_argument("--force", action="store_true", help="Allow overwriting --out.")
    sp_sum.add_argument("--yes", action="store_true", help="Confirm summarizing >20 files.")
    sp_sum.set_defaults(func=cmd_summarize)

    sp_code = sub.add_parser("code", help="Coding Advisor and Helper using local FLM model.")
    sp_code.add_argument("prompt", help="Question or task description.")
    sp_code.add_argument("--file", action="append", default=[], help="Context file (repeatable).")
    sp_code.add_argument(
        "--mode",
        choices=sorted(CODE_MODES.keys()),
        default="advise",
        help="Assistance mode.",
    )
    sp_code.add_argument("--model", help="Override default FLM model ID.")
    sp_code.add_argument("--out", help="Write Markdown output to this path.")
    sp_code.add_argument("--force", action="store_true", help="Allow overwriting --out.")
    sp_code.set_defaults(func=cmd_code)

    sp_org = sub.add_parser("organize", help="Read-only storage scanner and organization planner.")
    sp_org.add_argument("dir", help="Directory to scan (read-only).")
    sp_org.add_argument("--depth", type=int, default=2, help="Max scan depth (default: 2).")
    sp_org.add_argument("--max-files", type=int, default=200, help="Max files in listing.")
    sp_org.add_argument(
        "--scan-only",
        action="store_true",
        help="Print only the local Python scan manifest (zero LLM call).",
    )
    sp_org.add_argument("--model", help="Override default FLM model ID.")
    sp_org.add_argument("--out", help="Write plan to this Markdown path.")
    sp_org.add_argument("--force", action="store_true", help="Allow overwriting --out.")
    sp_org.set_defaults(func=cmd_organize)

    return p


def main() -> int:
    parser = build_parser()
    args = parser.parse_args()
    cfg = load_config(args.config)
    try:
        return args.func(args, cfg)
    except (FileExistsError, FileNotFoundError, RuntimeError) as e:
        print(f"Error: {e}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    raise SystemExit(main())

# Ventavere Flow AI System: System Blueprint (Draft, saved 2026-12-29)

Status: design stage. Nothing in this file is implemented except where noted.
Owner and architect: Hazushiro. Items marked (proposal) were suggested by
Claude and are not yet decided by the owner.

## 1. The system in one picture

```
                    +--------------------------------+
                    | BASTION (doctrine, all layers) |
                    +--------------------------------+
   +-----------+     +-----------------+     +------------------------+
   | TUI (C++) | --> | FRONTEND (Py)   | --> |      ENGINE (C++)      |
   | screen    |     | main, commands, |     | deterministic modules  |
   +-----------+     | prompt templates|     +-----------+------------+
         |           +-----------------+                 |
         +---------------------------------------------->+  (TUI can also
                                                          |   call engine)
                                                          v
                                              Lemonade 127.0.0.1:13305
```

- Engine (C++): deterministic mechanisms only. No decoration, no prompts.
- Frontend (Python): main, workflow commands, prompt templates. Stays thin.
- TUI (C++): the screen. Drives the engine.
- Bastion: the owner's security doctrine. Not a module; a rule set that every
  layer follows.

Language boundary: C++ tools are plain command-line programs with a fixed
output contract (TSV or JSON lines on stdout). Python and the TUI call them
via subprocess. The engine is testable with no UI.

## 2. Engine modules

| Module           | Job                                                  | Status                     |
| :--------------- | :--------------------------------------------------- | :------------------------- |
| Hardware check   | RAM guard; disk usage vs the Laws' 50% root rule     | Done (hwcheck.cpp)         |
| Scanner          | Read-only directory walk                             | Done, incl. --tsv (Block 6)         |
| Reader           | File reading with size limits, then chunking         | Python version exists      |
| Data sorter      | Group and rank scanner output into a manifest        | Partly in Python           |
| Lemonade client  | Load, unload, chat, health, stats                    | OPEN, see section 6        |
| Token storage    | Per-run telemetry: tokens, speeds, cache hits        | Not started                |
| CMD settings     | Config loading                                       | Python version exists      |
| Flow guardrail   | Rules enforced around the client, input and output   | Rules written, no code yet |
| Storage I and II | See section 3                                        | Not started                |

## 3. Storage I and II

The owner described the storage as holding results, manifests, history, logs,
and verified sources (open source code, official downloadable PDFs).

Suggested split (proposal):

- Storage I, working data: results, manifests, history, logs. Append-friendly
  and disposable.
- Storage II, verified sources: open-source code and official PDFs. Each entry
  records URL, download date, license, and a SHA-256 hash, so a changed or
  tampered source can be detected later.

Rules: the scanner never writes into either store. All writes go through one
module, so "never overwrite without --force" has a single enforcement point.

## 4. Workflows (Frontend)

Each workflow = prompt template + model tier + guardrail profile.

| Workflow            | Tier (initial)    | Status                         |
| :------------------ | :---------------- | :----------------------------- |
| Summarize           | llama3.2-3b       | Exists in Python               |
| Code (advise/review)| gemma4-it-12b     | Exists                         |
| Organize            | llama3.2-3b       | Exists (read-only plan)        |
| Data Analyzer       | to be decided     | New official workflow          |
| Language Translator | to be decided     | New official workflow          |
| Code Writer/Tester  | gpt-oss-20b       | New; needs the Bastion most    |

## 5. Data flow

```
 files --> scanner --> reader/chunker --> data sorter
                                               |
                                               v
  prompt template (Frontend) ----------> GUARDRAIL, input side:
                                          delimit file content as data,
                                          enforce ignore list, size caps
                                               |
                                               v
                     hardware check --> LEMONADE CLIENT --> Lemonade
                      (RAM gate)              |
                                              v
                                    GUARDRAIL, output side:
                                     model text is untrusted,
                                     never executed
                                              |
                          +-------------------+------------------+
                          v                                      v
                    token storage                          Storage I
                    (stats, speeds)                    (results, history)
```

Storage II (verified sources) feeds the reader as trusted-by-hash input.

## 6. Lemonade client: findings so far (no recommendation yet)

Read-only probe on 2026-12-29 (server 2026.45.3):

- /api/v1/health, /models, /stats, /system-info answer with JSON.
- /api/v1/stats already reports cache_tokens, input/output token totals,
  tokens_per_second, and time_to_first_token. Token storage could poll and
  log it instead of computing these itself.
- Health reports a WebSocket port (9000). Purpose not yet examined.
- No OpenAPI document and no /docs page. Request shapes must come from source
  or testing.
- A `lemonade` CLI exists. Not yet inspected.

Not yet checked: chat/completions streaming behavior, load/unload endpoints,
per-request telemetry fields in the response, whether any auth exists.

Decision pending: how the C++ client talks to the server (hand-rolled POSIX
HTTP/1.1, another approach). Options to be compared after the checks above.

## 7. Bastion: draft doctrine seeds (proposal, owner authors the final text)

1. Read-only by default. Any write is explicit and goes through one module.
2. Model output is untrusted data. Never executed, never turned into a shell
   command.
3. File content sent to a model is data, not instructions.
4. Loopback only. The engine opens no outbound connections.
5. Generated code runs only in an isolated sandbox with no access to
   sensitive directories (.ssh, .gnupg, .pki, .claude, .gemini).
6. Sources are verified by hash and provenance.
7. A human approves every destructive or outward-facing step.
8. Everything is logged to Storage I.

## 8. Open decisions

| Decision                                         | Status                          |
| :----------------------------------------------- | :------------------------------ |
| Lemonade client approach                         | Investigating (section 6)       |
| JSON handling in C++ (hand-rolled or small lib)  | Open, depends on the client     |
| TUI in C++: raw ANSI or ncurses                  | Open (ncurses is a dependency)  |
| Meaning of the sketch's dashed line              | Assumed "core above, later below"; suggest moving the Guardrail above the line |
| Scanner output format                            | DECIDED: TSV v1 for scanner data; JSON reserved for the Lemonade client |
| Model tiers for Analyzer and Translator          | Open                            |

## 9. Build order

1. Machine-readable scanner output (so the output contract exists). DONE (Block 6).
2. Hardware check (DONE, hwcheck.cpp) and CMD settings (small).
3. Lemonade client plus a mock server for tests, after section 6 is settled.
4. Guardrail, then reader/chunker and data sorter.
5. Token storage, then Storage I and II.
6. Frontend re-pointed at the engine, one command at a time.
7. New workflows, then the TUI.

## 10. Related files

- SPEC.md: scanner.cpp block contract and review checklist.
- VENTAVERE_AI_PLAN.md: model pool and orchestration rules.
- TUI_BLUEPRINT.md: terminal interface notes.

# Ventavere Flow: TUI Blueprint (Draft, saved 2026-12-29)

Status: idea stage. Nothing here is implemented. Owner: Hazushiro.

## 1. Goal

A retro ASCII-style terminal interface for Ventavere Flow that feels
satisfying to use. The interface is a separate layer from the engine.

## 2. Layering (core idea)

| Layer  | Job                                              | Language |
| :----- | :----------------------------------------------- | :------- |
| Engine | Scan, chunk, talk to Lemonade, log telemetry     | C++      |
| Screen | Draw panels, status bar, menus, stream output    | TUI      |

Rules:
- The UI contains no logic. The engine prints no decoration.
- The engine is testable without the UI. The UI can be swapped later.

## 3. Screen mock (starting point, change freely)

```
+-- VENTAVERE FLOW -----------------------------+
| NPU: aie2p  | Model: llama3.2-3b  | RAM 26 GiB|
+-----------------------+-----------------------+
| [1] Summarize         |  output pane          |
| [2] Code advisor      |                       |
| [3] Organize (scan)   |                       |
| [4] Status / Unload   |                       |
+-----------------------+-----------------------+
| tok/s: --   cache: --   > _                   |
+-----------------------------------------------+
```

## 4. TUI implementation options (undecided)

1. Plain ANSI escape codes + termios. Zero dependencies, most educational.
   Cost: handle resize and raw key input by hand.
2. ncurses (C/C++). Handles redraw/resize/keys, but is a system library
   (breaks the zero-dependency rule).
3. Python curses. Standard library, fastest way to prototype the look;
   engine stays in C++ behind it.

## 5. Plan for next session

1. Backend smoke test: `./vflow.py status`, then one chat/completions
   call to llama3.2-3b-FLM (measure the second request, not the first).
2. Design the screen layout (paper or ASCII) and pick a TUI option.
3. Minimal C++ `flowcheck`: GET /health, one POST /chat/completions,
   print reply plus prefill_speed_tps, decoding_speed_tps, cached tokens.
4. Compare against the Python baseline; send the same system prompt
   twice to check the prefix cache hit.

## 6. Reminders

- max_models.llm = 1: do not switch models mid-test.
- gpt-oss-20b-FLM needs max_tokens >= 1024.
- Keep the system prompt byte-identical at the front of every request.
- Untrusted file content sent to a model is data, not instructions.
  Never execute model output.

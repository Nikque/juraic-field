# Windows GUI

[日本語](GUI_README.md)

Run `JuraicFieldGenerator.exe` on Windows 10 or 11 (x64). No installation, extra DLLs, .NET or browser are required. The Visual C++ runtime is linked statically. You can still use the CLI via `random_19_chain.exe` or `run.cmd`.

The generator has its own language setting. Use **言語 / Language** at the top right to switch immediately. Each launch starts in 自動 (Auto), which uses Japanese for a Japanese Windows display language and English otherwise. Choose 日本語 or English to override it for this session.

The language switch updates the window, controls, results list and playback labels. To choose the command-line language, run `random_19_chain.exe --language=en` or use `--language=ja`. The default, `--language=auto`, follows the Windows display language when both output streams go to the console. If either is redirected, Auto uses Japanese.

## Controls

1. Edit the settings and click **Generate**. Defaults are a 6 × 12 field, 19 waves, 100 boards, seed 20261004, four colors, beam width 48, two candidates per parent, 100000 attempts, 0–0 extra pieces and 0 threads (automatic). Select [10 × 18](#10--18-fields) under **Field** for chains of 1–47 waves.
2. Select results even while the search runs. **Cancel** keeps saved boards. You can change the settings and start again.
3. Each result opens just before firing, with the last pair in place. White rings mark the first four pieces to clear. Yellow rings mark the last pair. Letters R/G/B/Y/P distinguish the colors.
4. Use **Back**, **Next**, **Before firing**, **End** or the slider. **Before firing** returns to the initial result. **Play** starts at the current frame or restarts at the end. Choose 900, 450 or 150 ms per frame. Both generated and edited boards show the gaps after each clear, then the board after the drop. There is no separate highlight frame before a clear. The generator does not produce a sequence of moves from an empty field.
5. Outside input fields, press ↑ to go back, F to advance and Space to play or stop. The right panel shows chain length, piece count, current wave and score, the coordinates of the first four pieces to clear and every possible last pair with its orientation and coordinates.
6. Choose Ishikawa, Taisen Park or mattulwan (pndsng mirror). **Copy URL** and **Open URL** use the complete result, regardless of the playback frame. **Save URLs** exports the result list, including previous runs and loaded results.
7. **Load INI** reads a UTF-8 `config.ini`. **Save settings as…** opens a file dialog with overwrite confirmation. The app does not overwrite existing settings at startup.
8. **Load result** verifies and opens a `.jfchain` file. You can also run `JuraicFieldGenerator.exe "board.jfchain"`. Try the included `sample-19chain.jfchain` (6 × 12) and `sample-47chain.jfchain` (10 × 18).

The count, elapsed time and message below the bar refresh only when they change. Once the search ends, the app stops repainting unchanged text and progress.

## Board editor and simulation

**Edit board** imports the displayed frame the first time you open the editor. It keeps your edits on later visits. **Back to results** returns to the original verified result. Edits never overwrite that result.

Use **Load board** to open `editor-demo.jfboard`, which contains every piece type. Its point pieces require mattulwan for URL export.

- Select a piece in the palette. A blue border marks the selection. Click or drag to place it. Right-click or use **Erase** to remove it. Tab and Space also select pieces.
- Use any of the 6 × 13 or 10 × 19 cells, including the hidden row. Gaps and floating pieces stay in place. There is no row 14 or 20 respectively.
- **Undo** and **Redo** also work with Ctrl+Z and Ctrl+Y when the board has focus. The editor remembers up to 256 actions. One drag counts as one action.
- **Clear** empties the board and can be undone. **Use result frame** imports the last frame viewed in the results.
- **Play**, **Next** and **End** calculate the chain. Use the playback controls to see the initial drop, each clear and change, and each subsequent drop.
- **Start board** returns to the original edit. Clicking a simulation frame starts editing from that frame.
- **Save board** and **Load board** use `.jfboard` files, preserving gaps, special pieces and walls. You can also run `JuraicFieldGenerator.exe "board.jfboard"`. Generated `.jfchain` files separately store the trigger and last pairs.
- When closing with unsaved changes, save, discard or cancel. Cancelling the save dialog also cancels closing.
- **Copy URL**, **Open URL** and **Save URL** use the board before simulation. Unsupported formats disable these buttons. The lower right panel explains why.

| Piece | Behaviour |
|---|---|
| Five colors | Connected groups of at least four of one color clear in the bottom 12 rows. |
| Garbage (○) | Clears beside a clearing color, including above or below. Garbage cannot clear other garbage. |
| Point ($) | Clears like garbage. Each piece adds 50 points once, even if hit from multiple sides. |
| Hard (H) | One side hit in a wave turns it into garbage. Two or more clear it. |
| Iron (I) | Drops but survives normal clears. |
| Wall (#) | Fixed and permanent. Pieces drop independently above and below each wall. |

Row 13 is exempt from clears and hard-piece changes. Everything except walls can drop from it.

The bitboard core handles color groups, clears and the chain, color and group bonuses. The editor handles special pieces and walls, which never appear in random generation.

Scoring uses the real game's bonuses. A hard piece adds 10 base points when converted or 60 when cleared from multiple sides at once. Point pieces add 50 each separately. Scores exclude manual drop points, all clear carryover and garbage sent in versus play. External simulators and their settings may differ in scoring and special piece behaviour.

Extra pieces must satisfy `0 ≤ min ≤ max ≤ 78 − 4 × chain length`. The displayed limit updates with the chain length. Invalid settings are rejected before generation and never rounded. Seeds retain full unsigned 64-bit precision.

## 10 × 18 fields

Choose **10 × 18** under **Field**. Generation and **Clear** in the editor use 10 columns and 19 rows including the hidden row. See [field rules](GENERATOR.en.md#10--18-fields).

- Chain lengths run from 1 to 47. The upper limit is `188 − 4 × chain length`. Labels update with the field size.
- A result may read “10×18 / 47-chain / 188 pcs”. Playback, triggers and last pairs work as on the smaller field.
- No supported simulator accepts this size. **Copy URL** and **Open URL** are unavailable. **Save URLs** exports only six-column results and reports the skipped boards.
- Runs save `config.ini`, `generator.log`, `board-N.jfchain` and `boards_10x18.txt` with board codes. The three URL files are omitted.
- Wide results use `.jfchain` version 3 and editable boards use `.jfboard` version 2, with a field size line. Six-column files still use versions 2 and 1 respectively. Both versions load.
- All editor pieces work here too. Row 19 is exempt from clears and hard-piece changes. Only walls stay fixed.

## Output and cancellation

The default folder is `results` beside the executable. Edit the path or click **Browse…**. Each run creates a new `run-date-time-milliseconds-PID` folder. Its absolute path appears at the bottom.

| File | Contents |
|---|---|
| `config.ini` | Settings for this run |
| `19chain_urls.txt` | Completed boards in Ishikawa format |
| `simulator_urls.txt` | Completed boards in your chosen format |
| `url-format.txt` | Format at launch (ishikawa, park or mattulwan). You cannot change it during generation. |
| `generator.log` | UTF-8 log with boards, triggers and last pairs for independent Python verification |
| `board-N.jfchain` | Version 2 result with board, trigger, possible last pairs, chain length and seed |

Both URL lists flush after each save. Cancelling keeps partial results. The GUI leaves the CLI settings and history alone. It checks duplicates only within the current run. Identical seeds and settings reproduce the same boards even with a different thread count. The GUI cannot search against CLI history or exclude duplicates across runs.

The log and `19chain_urls.txt` always use Ishikawa for duplicate detection and independent verification. Use `simulator_urls.txt` for your chosen format. Changing formats later leaves existing files intact. **Save URLs** offers a separate file with overwrite confirmation. The initial choice is Ishikawa and is independent of `config.ini`.

Closing requests cancellation and waits for the worker. Reaching the attempt limit can still yield useful results. Check the output folder and `generator.log` if anything looks wrong. The list keeps earlier runs until you close the app. Reload `.jfchain` files after restarting.

## Implementation and distribution

The C++20 GUI uses Win32 controls and GDI. It reads the engine's `Solution` directly. Typed `GeneratorHooks` report progress and saves. The search checks an atomic cancellation flag at each parent expansion. It uses the configured thread count, a shared progress snapshot and a queue for results and completion. Settings and further starts are disabled during generation. Playback and selection remain available.

The CLI and GUI link the same engine in `core/` and `generator/`. Cancellation code 3 is internal to the GUI. CLI exit codes remain 0, 1 and 2.

Frames use the engine's `findWave` and gravity routines, including their counterparts in `generator/grid_field.h` for wide boards. Generated chains clear four pieces per wave. The hidden row can drop but cannot clear.

## Build from source

Install Visual Studio 2022 with C++ tools, the Windows SDK, CMake 3.16 or later and Python 3. Only the tests need Python.

```powershell
cmake -S . -B build -DPython3_EXECUTABLE="C:/path/to/python.exe"
cmake --build build --config Release
ctest --test-dir build -C Release --output-on-failure
.\build\Release\JuraicFieldGenerator.exe
```

For Ninja, run `cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release` in a Visual Studio Developer Command Prompt to set the MSVC and Windows SDK paths.

To create a folder and ZIP, run `powershell -File tools/package_gui.ps1 -BuildDirectory build -Destination artifacts/juraic-field-generator-windows-x64`. Choose a new destination. Packaging stops if it already exists to protect your settings.

Tests cover input, boundary cases, saving results, native window integration via `--self-test output-folder` and independent playback of GUI results. The integration test controls only its own window. On systems where the window cannot be displayed, `JURAIC_SELFTEST_SKIP_PIXELS=1` skips only the direct screen comparison.

```powershell
python tests/verify_output.py "results/run-.../generator.log" --allow-extra
```

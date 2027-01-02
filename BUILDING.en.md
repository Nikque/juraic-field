# Build and test

A C++20 compiler (e.g. Visual Studio 2022) and CMake 3.16 or later are needed.

- On x64 the code uses SSE4.1 and POPCNT. PEXT/PDEP is used or not according to the CPU, decided at run time.
- For other CPUs, a plain 64-bit implementation is included as well (`core/field_bits.h`).
- The GUI of the board generator is Windows (MSVC) only.
- The game runs on Direct2D and XAudio2 on Windows, and on SDL 3 on Linux. The Linux steps follow the Windows
  SDL 3 steps.
- The generator's CLI, the AI tools (`ai_match` and others) and the tests of the core, the game, the AI and
  the network code also build with GCC and Clang.
- On macOS the game is built as an app (`JuraicField.app`). The GitHub Actions workflow
  `.github/workflows/macos.yml` builds and tests it on Macs with Apple silicon.
- The Android version is built from `android/` with Gradle. Pass the unpacked SDL 3 release folder with
  `-PsdlSource=`; SDL's Android parts (its Java code and the Gradle wrapper) are taken from there too. The
  steps are in `.github/workflows/android.yml`.

```powershell
cmake -S . -B build
cmake --build build --config Release
ctest --test-dir build -C Release --output-on-failure
```

Then start the game with `.\JuraicField.exe` in `build/Release`.

Always measure performance with a **Release** build. The build copies the pictures and the music of `media/`
next to the executable (`background`, `bgm`).

### The AI's route tables (`route-tables`)

At start the game reads the AI's route tables from these three files (the setting `aiRouteTables=1`, the default). All of them are in git, and a build copies them into the folders of the same names next to the game (macOS: inside the application; Android: inside the APK).

| File | Size | What it holds |
| --- | --- | --- |
| `route-tables/routes.bin` | about 0.4 MB (386,944 bytes) | dropping a pair straight down, and a table for screen capture |
| `route-tables/default.bin` | about 2.2 MB (2,171,384 bytes) | without cancels, the inputs that bring the next pair soonest |
| `lv50/ways.bin` | about 3.9 MB (3,852,357 bytes) | with cancels, the inputs that bring the next pair soonest |

Without a table the AI searches for the inputs (and takes longer to decide). The search has a limit, so it can miss the soonest inputs.

`routes.bin` holds these three tables:

| Table | What it holds |
| --- | --- |
| `straight-default` | dropping a pair straight down, without cancels |
| `straight-recorded` | dropping a pair straight down, with cancels |
| `picture-recorded` | whether the Ex of the real game's screen capture can skip its search for a shorter way (`shortenPictureWay`) |

- The tables are keyed by the state of each column (its height and the piece in the 14th row) and the placement. Many fields have the same run of answers, so runs that are the same are stored once.
  - The two `straight` tables are followed column by column, from the last two columns on. They also hold the fields with a piece floating in the 14th row.
  - `picture-recorded` stores the same runs of the left three columns once, and those of the right three. It lets a search be skipped only where the search was read to its end and found no shorter way.
- Two tools make them. This takes much CPU time.
  1. `tools/route_table_gen` makes `picture-recorded` as a `.jrt` file, not folded, and `fold` makes one file of it (its use is at the top of `tools/route_table_gen.cpp`). `fold` reads that file again and compares the answer for every field and placement with the table before the folding. The `.jrt` files are not in git.
  2. `run - <work folder> <first> <end> <seconds>` of `tools/route_tree_gen` makes the two `straight` tables in parts.
  3. `route_tree_gen merge <work folder> <file to write> <file of step 1>` makes `routes.bin` of the three tables.
- When the file is read, its checksum is checked. Unless it is the one the source knows (`CHECKED_DIGEST` in `ai/route_tables.h`), the samples kept in each table are searched again too; the test `ai_route_tables` does so for the file in git, so the game need not each time it starts. Change that value when you put in a file made anew. A file that is broken or of another length, and tables made for another version or other settings, are not used. The `.jrt` files of the versions up to v1.1 are not read.
- `route_table_tests` (the CTest `ai_route_tables`) checks the keys, the lookups, the folding and the refusal of broken files
  and of tables that do not agree. It also searches fields and placements of the `routes.bin` in git, drawn at random, again.
- The PGO training (`tools/native_training.py`) trains the lookups in the tables next to the game too. The check after the
  training (`--recheck`) writes how often they were looked up as `route tables in all rounds: … hits, … misses`. On Windows
  it also plays the way of the real game's screen capture (`--check-picture-rounds`).
- The evaluation of a field by the AI up to Lv 39Ex (`buildValue` in `ai/build.h`) is also built with AVX2 and with AVX-512 instructions by MSVC and GCC for x64 (`ai/build_wide.cpp`), and one of these is chosen as the program starts where the processor has them. All give the same answers. With the environment variable `JURAIC_BOARDS=plain` the one without them is used on every processor: the PGO training runs it, and the check after the training runs both.

### The weights and the input table of Lv50 (`lv50/`)

`lv50/net.lbin` (the weights of the network, about 5.7 MB) and `lv50/ways.bin` (the inputs that place a pair, about 3.9 MB) are in git. A build copies them into the folder `lv50` next to the game (macOS: inside the application;
Android: inside the APK). `net51.lbin` has the weights of Lv51; `net51ex.lbin` has those of Lv51Ex, which reads every pair to
come.

- The network (`lv50/net/lnet.h`, `lnet_body.h`) runs on x64 and arm64. On x64 it picks the fastest of SSE4.1, AVX2,
  AVX-VNNI and AVX-512 that the processor has, as the game starts (SSE4.1 only when built with Clang). Build without Lv50
  with `-DJURAIC_NET_SEAT=OFF`.
- `ways.bin` has, for every field (including floating pieces in row 14) and every placement, the inputs that bring the next pair soonest, searched
  to the end: the soonest of all, those that let the down button go and the quick turns that take the child below included; of those as
  soon, the ones that hold the down button all along. It has them for two clocks, that of a match in the game and that of the real game.
  It holds the inputs themselves, not only their frames, and Lv50 plays them as they are.
  - `lv50_ways_gen <work folder> <threads> <file to write>` makes it (about five hours with 4 threads). Stopped anywhere,
    the same command goes on from there (delete the file ending in `.taken` of the part it was at). With the number of a first part (0 to 43)
    as the last word, several runs can share the work.
  - Use version 7 for both `ways.bin` (with cancel) and `default.bin` (without cancel). The latter uses one clock and excludes fields with floating pieces in row 14. Both tables group row numbers for fields that differ only in column four and share identical groups.
  - `lv50_ways_gen pack <version 6 file> <new version 7 file>` checks and converts an unpacked version 6 table. The control rules stay the same. The game rejects both version 6 formats.
  - When replacing a table, update its checksum in `lv50/net/way_store.h`. Use `CHECKED_WAYS` for `ways.bin` and `CHECKED_DEFAULT` for `default.bin`.
  - `lv50_ways_gen update <old version 7 ways.bin> <work folder> <threads> <file to write>` makes it from the table before (about ten minutes with
    4 threads). Use it only after a change of the control rules that does no more than take inputs away from pairs under a piece in the
    14th row. The tool replays each input sequence under the current rules. It repeats the search only when the
    result differs from the stored value.
  - `lv50_ways_gen check <ways.bin> <threads> <count> <seed>` searches fields and placements drawn at random again, one by one, and
    compares them with the table. With `floats` at the end only pairs are drawn whose axis goes through the 13th row on a field with a
    piece floating in the 14th. With `plain` as the last word they are also compared with every input played frame by frame, without
    any estimate (seconds for each).
  - The fields with a piece left in the 14th row over an empty cell after a chain are in the table as well. Such a piece changes the inputs
    only of a pair with its axis in the 13th row, so most of these fields have the inputs of the field without it; the others are searched.
- `--check-lv50-match <report>` checks Lv50 without a window: three rounds that are the same on every machine, and 20
  seconds at the speed of a match. The three rounds are also played with each of the other instruction sets the processor
  has, and must be the same. The PGO training runs this check too, so that all of them are trained.
- After replacing the weights of Lv51Ex (`net51ex.lbin`), make three files of `tests/fixtures` anew. Check in the diff that nothing changed
  for the weights you did not replace.
  1. `cmake -DWRITE=ON -P tests/lv50_weights.cmake` writes the SHA-256 of the weights (`weights.sha256`).
  2. `lv50_match_tests --write-ex <folder of the repository>` writes the fixed rounds (`lv51ex-match.txt` and
     `ex-switch.txt`) and the marks of the weights (`lv50/marks.txt`). Where this list is beside the weights, the game takes a file
     with another mark for a damaged one and does not use it (weights the list does not name are not compared).

On Windows, when SDL 3 is found, PlayStation pads and the Switch Pro Controller and Joy-Con are read through it.
Once another program has asked these pads to send reports of their own kind (the Pro Controller on USB always
does), the generic reading of Windows sees directions and buttons held that nobody holds.

Without SDL 3 the game still builds, and it reads those pads the generic way. Build SDL 3 as a static library
and point `CMAKE_PREFIX_PATH` at it:

```powershell
# SDL 3 (in the unpacked SDL3-3.4.18.tar.gz of https://github.com/libsdl-org/SDL/releases)
cmake -S . -B build -A x64 -DSDL_SHARED=OFF -DSDL_STATIC=ON -DSDL_TESTS=OFF -DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreaded -DCMAKE_POLICY_DEFAULT_CMP0091=NEW -DCMAKE_INSTALL_PREFIX=C:/sdl3
cmake --build build --config Release
cmake --install build --config Release

# Juraic Field
cmake -S . -B build -DCMAKE_PREFIX_PATH=C:/sdl3
```

On Linux the game is built when SDL 3 is found; without it, only the game is left out. Build SDL 3 as a static
library and point `CMAKE_PREFIX_PATH` at it. The single-file libraries that read pictures, music and fonts
(stb_image, stb_truetype, dr_flac, dr_mp3, dr_wav) are in `third_party/`.

```bash
# SDL 3 (in the unpacked SDL3-3.4.18.tar.gz of https://github.com/libsdl-org/SDL/releases)
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DSDL_SHARED=OFF -DSDL_STATIC=ON -DSDL_TESTS=OFF -DSDL_X11_XTEST=OFF -DCMAKE_POSITION_INDEPENDENT_CODE=ON -DCMAKE_INSTALL_PREFIX=$HOME/sdl3
cmake --build build && cmake --install build

# Juraic Field
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_PREFIX_PATH=$HOME/sdl3
cmake --build build
ctest --test-dir build --output-on-failure
./build/JuraicField
```

The development packages SDL 3 needs to build on Ubuntu 22.04: `cmake ninja-build pkg-config libasound2-dev libpulse-dev
libpipewire-0.3-dev libx11-dev libxext-dev libxrandr-dev libxcursor-dev libxfixes-dev libxi-dev libxss-dev
libxkbcommon-dev libwayland-dev libdecor-0-dev libdrm-dev libgbm-dev libgl1-mesa-dev libgles2-mesa-dev
libegl1-mesa-dev libdbus-1-dev libudev-dev`

On Linux the build also copies the font (`media/fonts`) to `fonts`.

| Test | What it checks |
| --- | --- |
| `core_and_generator` (SSE and portable versions) | the bitboard clearing, gravity and score on random boards (with gaps, garbage and the 13th row) against a cell-by-cell reference; the candidates of the backward step against the full chain check of v0.3.0 (`tests/reference/`) |
| `game_rules`, `game_independent_simulation` | the rules of the game move by move (pieces, placements, chain waves, score, passing garbage) against a cell-by-cell implementation, and the same records again with an independent simulator in Python |
| `game_frames` | the game frame by frame (frames of falling and locking, pre-input, reachable places) against measured tables and exhaustive inputs |
| `game_linked_rounds` | the late garbage of network matches: in whatever order the two seats advance, every frame equals a reference with a single ledger, and garbage never remains on both sides |
| `net_match_over_a_line` | over a fake line inside the program that delays, loses and reorders, the two ends play the same match; refusing another version, leaving, disconnecting, a rematch; handling data that breaks the rules (the next opponent after one that cannot join, too many frames sent ahead, a delay out of range, values impossible as times) |
| `net_udp_on_this_machine` | real UDP sockets used only inside this PC (`::1`): datagrams that are too long are skipped, the next opponent can join after one that cannot join or after unrelated data, datagrams from other senders have no effect during a match, the number of datagrams read per frame is limited |
| `lv50_level` | the rules Lv50 plays, and the number of the level in the settings |
| `lv50_ex` | the fixed rounds of Lv51Ex are those of `tests/fixtures`; only while the pairs to come are not seen do the weights of Lv51 play |
| `lv50_weights` | the weights in `lv50/` are those of `tests/fixtures/weights.sha256`, and the builds and packages of every system take all of them |
| `lv50_reply` | the frames, the garbage and the offsets Lv50 counts on when it reads its answers to a chain, against the rounds of the engine (skipped without a `ways.bin` of the right version) |
| `replay_files` | reading replay files: what the game wrote reads back as it is; network replays with no delay or a delay out of range, and cut-off files, are refused |
| `ai`, `ai_match_same_result`, `ai_toko_same_result`, `ai_tune_same_result` | the versus AI (search, reading, decisions, clock, levels, setting switches) and self-tests of the AI tools |
| `all_chain_lengths` | generates the 228 settings of 1-19 chains × 3/4/5 colours × extra pieces (none, one, the largest number, a range up to it) and verifies every board independently |
| `grid_field_and_search` | the field type and search also used for 10 × 18 (`generator/grid_field.h`, `grid_generator.h`): on 6 × 13, clearing, gravity, score, the reach rule and the backward candidates match the current core, and each attempt makes the same board as the current search; on 10 × 19, clearing and gravity on random boards against a cell-by-cell reference, and the hidden 19th row, the game-over cells, the reach rule and the generated boards |
| `all_chain_lengths_10x18` | on 10 × 18, generates 1-47 chains × 4/5 colours × extra pieces (none, one, the largest number, a range up to it) and 1-47 chains in three colours × extra pieces (none, one, a range up to the largest), and verifies every board independently |
| `config_and_generation_integration` | reading the settings, refusing invalid values, appending to the history, skipping duplicates, the same output for any thread count (including 10 × 18 boards, and the independent verifier catching a rewritten board) |
| `independent_output_verification` | independent verification of the bundled example output |
| GUI tests (6) | settings, file formats, playback, editing, special pieces, an integration test with a real window and the independent verification of its output, the console code page |

The game has self tests that need no window:

```powershell
.\build\Release\JuraicField.exe --screenshot shot.png 0        # the menu as a picture (and the music is checked)
.\build\Release\JuraicField.exe --screenshot shot.png 3003     # a scripted match, saved and played back as a replay
.\build\Release\JuraicField.exe --screenshot shot.png 30008    # a network match over a line inside the program (both ends, the replay, the host's rules)
.\build\Release\JuraicField.exe --check-replay replay.jfreplay # plays each round once and writes its result. For solo saves made by 1.3 or later, also checks position, orientation and fractional fall of the active pair. Exit code 8 on mismatch
```

The output of the generator can also be checked with the independent verifier in Python:

```powershell
python tests/verify_output.py tests/fixtures/solutions.log --allow-extra
.\build\Release\random_19_chain.exe config.ini > generator.log
python tests/verify_output.py generator.log --allow-extra
```

## Folders

| Place | What it holds |
| --- | --- |
| `core/` | the bitboard core (headers only): `field_bits.h` (96-bit sets), `bit_field.h` (board, clearing, gravity, score), `reach.h` (reach rule), `rng.h` (random numbers) |
| `game/` | the rules of the game (headers only): rules, frame counts, the pieces, the controls, one player, a round of two, and the late garbage of a network match |
| `ai/` | the versus AI (headers only): search, evaluation, reading, tactics, the clock, the levels, the settings |
| `play/` | the game itself: screen, sound, input, settings, replays, network; the parts of Windows (Direct2D, XAudio2, Media Foundation, Win32) and of Linux (SDL 3, a drawing engine of its own, `raster.h`) apart by `#ifdef` |
| `generator/` | backward beam search, last pair check, full condition check, settings, parallel runs; the field type and search for 10 × 18 (`grid_field.h`, `grid_generator.h`, `grid_runner.cpp`) |
| `app/` | the CLI entry point and console output |
| `gui/` | the Windows GUI of the board generator, the editor, URL output, result files |
| `lv50/` | Lv50: the network, the tree search, its seat in a match, the weights (`net.lbin`, `net51.lbin`, `net51ex.lbin`) and the input table (`ways.bin`) |
| `media/` | the pictures and the music that come with the game, how they were made, and the font of the Linux version (`fonts/`) |
| `third_party/` | the single-file libraries the Linux version uses (stb, dr_libs), ViGEmClient the Windows version uses for its virtual pad, and their licences |
| `tests/` | the tests; `tests/reference/v030_engine.h` is the v0.3.0 engine kept for comparison |
| `tools/` | matches between AIs (`ai_match`), measuring and tuning solo search (`ai_toko`, `ai_tune`), benchmarks, the reach rule comparison, making the AI's route tables (`route_table_gen`, `route_tree_gen`), making the input table of Lv50 (`lv50_ways_gen`), making the release packages |
| `examples/`, `benchmarks/` | examples of the generator and the record of its speed measurements |
| `licenses/` | licences and notices for code used by the versus AI; the licences of what the Linux version contains (SDL 3, stb, dr_libs, BIZ UDPGothic; SDL 3 also in the Windows version) and of ViGEmClient in the Windows version |

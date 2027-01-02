# ビルドとテスト

Visual Studio 2022 などの C++20 コンパイラーと、CMake 3.16 以降を使います。

- x64 では SSE4.1 と POPCNT を使います。PEXT/PDEP は、実行時に CPU を判定して使い分けます。
- それ以外の CPU 向けに、64bit 演算だけの実装も入っています（`core/field_bits.h`）。
- 盤面ジェネレーターの GUI は、Windows（MSVC）だけです。
- ゲーム本体は、Windows では Direct2D・XAudio2 で、Linux では SDL 3 で動きます。Linux の手順は、Windows の SDL 3 の手順の後にあります。
- ジェネレーターの CLI、AI のツール（`ai_match` など）、盤面コア・ゲーム・AI・通信のテストは、GCC と Clang でもビルドできます。
- macOS では、ゲーム本体はアプリ（`JuraicField.app`）になります。GitHub Actions の `.github/workflows/macos.yml` が、Apple シリコンの Mac でビルドとテストを行います。
- Android 版は `android/`（Gradle）で作ります。SDL 3 の配布版を展開したフォルダーを `-PsdlSource=` で渡し、SDL の Android 用の部品（Java と Gradle のラッパー）もそこから使います。手順は `.github/workflows/android.yml` にあります。

```powershell
cmake -S . -B build
cmake --build build --config Release
ctest --test-dir build -C Release --output-on-failure
cd build/Release
.\JuraicField.exe
```

性能測定は、必ず **Release** で行ってください。ビルドすると、`media/` の絵と曲が exe の隣（`background`・`bgm`）にコピーされます。

### AI の置き方の表（`route-tables`）

ゲームは起動の時に、AI の置き方の表を次の 3 つのファイルから読みます（設定の `aiRouteTables=1`、初期値）。どれも git に入っていて、ビルドするとゲームの隣の同じ名前のフォルダーにコピーされます（macOS はアプリの中、Android は APK の中）。

| ファイル | 大きさ | 中身 |
| --- | --- | --- |
| `route-tables/routes.bin` | 約 0.4 MB（386,944 バイト） | 組をそのまま下ろす操作と、画面認識で使う表 |
| `route-tables/default.bin` | 約 2.2 MB（2,171,384 バイト） | キャンセルなしの時の、次の組へ最も早く進める操作 |
| `lv50/ways.bin` | 約 3.9 MB（3,852,357 バイト） | キャンセルありの時の、次の組へ最も早く進める操作 |

表が無ければ、AI は探索で操作を求めます（判断に時間がかかります）。探索には上限があるので、最も早い操作を見つけられないことがあります。

`routes.bin` には、次の 3 つの表が入っています。

| 表 | 中身 |
| --- | --- |
| `straight-default` | キャンセルなしの時の、組をそのまま下ろす操作 |
| `straight-recorded` | キャンセルありの時の、組をそのまま下ろす操作 |
| `picture-recorded` | 実機の画面認識の Ex の操作を縮める探索を省けるか（`shortenPictureWay`） |

- 表は、盤の各列の状態（高さと 14 段目の駒）と置き方を鍵にした物です。盤が違っても答えの並びが同じになる所がたくさんあるので、同じ並びは 1 つにまとめてあります。
  - `straight` の 2 つは、右の 2 列から順に 1 列ずつたどる形です。14 段目に駒が浮いている盤も入っています。
  - `picture-recorded` は、左 3 列と右 3 列のそれぞれで、並びが同じ物をまとめています。省けるとするのは、探索を終わりまで調べて、もっと短い操作が無かった時だけです。
- 表は 2 つのツールで作ります。作るには多くの CPU 時間がかかります。
  1. `tools/route_table_gen` で、`picture-recorded` のまとめる前の表を `.jrt` ファイルに作り、`fold` で 1 つのファイルにまとめます（使い方は `tools/route_table_gen.cpp` の先頭）。`fold` は、書いたファイルを読み直し、すべての盤と置き方の答えをまとめる前の表と比べます。`.jrt` は git に入っていません。
  2. `tools/route_tree_gen` の `run - <作業フォルダー> <始めの番号> <終わりの番号> <秒数>` で、`straight` の 2 つを部分ごとに作ります。
  3. `route_tree_gen merge <作業フォルダー> <書き出すファイル> <1 で作ったファイル>` で、3 つの表を `routes.bin` にします。
- 読み込みの時に、ファイル全体の照合値を確かめます。ファイルの照合値がソースコードの `CHECKED_DIGEST`（`ai/route_tables.h`）と違う時は、表に入っている見本を探索でやり直して比べます。同じ時は、起動を速くするために省きます（`ai_route_tables` のテストがやり直します）。作り直した表を入れる時は、この値も書き換えてください。壊れたファイル、長さの違うファイル、別の版や別の設定で作った表は使いません。v1.1 までの `.jrt` は読みません。
- `route_table_tests`（CTest の `ai_route_tables`）が、鍵・引き方・まとめ方と、壊れたファイルや合わない表を断ることを確かめます。git にある `routes.bin` も、無作為に選んだ盤と置き方を探し直して比べます。
- PGO の学習（`tools/native_training.py`）では、ゲームの隣の表を引く所も学習します。学習の後の確かめ（`--recheck`）で、表を引いた数を `route tables in all rounds: … hits, … misses` と書きます。Windows では、実機の画面認識の道も `--check-picture-rounds` で流します。
- Lv 39Ex までの AI が盤を評価する計算（`ai/build.h` の `buildValue`）は、x64 の MSVC と GCC では AVX2 と AVX-512 の命令でもビルドし（`ai/build_wide.cpp`）、CPU が対応していれば起動の時にそちらを選びます。答えはどれも同じです。環境変数 `JURAIC_BOARDS=plain` を付けると、どの CPU でも、これらの命令を使わない方で計算します。PGO の学習は使わない方で流し、学習の後の確かめでは両方を流します。

### Lv50 の重みと操作の表（`lv50/`）

`lv50/net.lbin`（ネットワークの重み、約 5.7 MB）と `lv50/ways.bin`（組を置く操作の表、約 3.9 MB）は git に入っていて、ビルドするとゲームの隣の `lv50` フォルダーにコピーされます（macOS はアプリの中、Android は APK の中）。Lv51 の重みは `net51.lbin`、先の組まで見て打つ Lv51Ex の重みは `net51ex.lbin` です。

- ネットワークの計算（`lv50/net/lnet.h`・`lnet_body.h`）は、x64 と arm64 で動きます。x64 では、SSE4.1・AVX2・AVX-VNNI・AVX-512 から、その CPU で使える一番速い命令を起動の時に選びます（Clang の x64 では SSE4.1 だけ）。Lv50 を入れずにビルドするには `-DJURAIC_NET_SEAT=OFF` を指定します。
- `ways.bin` は、14 段目に駒が浮いている盤も含め、各列の状態と置き方のすべてについて、次の組へ最も早く進める操作を、打ち切りなしで探した表です。下を離す操作や、子を下へ回す素早い回転も含めた中で一番早い物で、同じ早さなら下を押し続ける操作を選びます。アプリの対戦と実機の 2 つの時計の分があります。フレーム数だけでなく操作の列も入っていて、Lv50 はそのまま打ちます。
  - `lv50_ways_gen <作業フォルダー> <スレッド数> <書き出すファイル>` で作り直せます（4 スレッドで約 5 時間）。途中で止めても、同じコマンドで続きから進みます（止めた所の `.taken` の付いたファイルは消してください）。最後に始めの部分の番号（0〜43）を付けると、いくつかを同時に動かして分担できます。
  - キャンセルありの `ways.bin` とキャンセルなしの `default.bin` は版 7 を使います。`default.bin` は時計が 1 つで、14 段目に駒が浮いている盤は含みません。どちらも 4 列目の状態だけが違う盤の行番号をまとめ、同じ並びを共有します。
  - `lv50_ways_gen pack <版6のファイル> <版7の新しいファイル>` は、行番号をまとめていない版 6 の表を照合してから変換します。操作の規則は変わりません。ゲームはどちらの形式の版 6 も読みません。
  - 表を入れ替える時は、`lv50/net/way_store.h` の照合値も更新してください。`ways.bin` は `CHECKED_WAYS`、`default.bin` は `CHECKED_DEFAULT` です。
  - `lv50_ways_gen update <更新元の ways.bin（版7）> <作業フォルダー> <スレッド数> <書き出すファイル>` は、前の表から作り直します（4 スレッドで約 10 分）。使えるのは、操作の規則を変えて、14 段目の駒の下でできる操作が減っただけの時です。前の表の操作をすべて今の規則で流し、表の値のとおりにならない所だけを探し直します。
  - `lv50_ways_gen check <ways.bin> <スレッド数> <件数> <種>` は、無作為に選んだ盤と置き方を、まとめずに探し直して表と比べます。最後に `floats` を付けると、14 段目に駒が浮いていて、軸が 13 段目を通る組だけを選びます。その後に `plain` を付けると、見積もりを使わずに 1 フレームずつすべての操作を進めた答えとも比べます（1 件に数秒かかります）。
  - 連鎖の後に 14 段目に駒が浮いて残った盤も入っています。浮いた駒が操作に影響するのは、軸が 13 段目にある組だけなので、ほとんどは浮いた駒を取り除いた盤と同じ操作です。残りの盤だけを探します。
- `--check-lv50-match <報告ファイル>` は、ウィンドウを開かずに Lv50 を確かめます。どの PC でも同じ手になる 3 局と、対戦と同じ速さの 20 秒を打ちます。3 局は、その CPU で使えるほかの命令でも打ち、同じ手になることを確かめます。PGO の学習もこれを流すので、どの命令の計算も学習します。
- Lv51Ex の重み（`net51ex.lbin`）を替えた時は、`tests/fixtures` の次の 3 つも作り直します。替えていない重みの値と手が変わらないことは、差分で確かめます。
  1. `cmake -DWRITE=ON -P tests/lv50_weights.cmake` で、重みの SHA-256（`weights.sha256`）を書き直します。
  2. `lv50_match_tests --write-ex <リポジトリのフォルダー>` で、決まった局（`lv51ex-match.txt`・`ex-switch.txt`）と、重みの印の一覧（`lv50/marks.txt`）を書き直します。ゲームは、重みの隣にこの一覧があって、印が違えば、そのファイルは壊れているとして使いません（一覧に名の無い重みは照らしません）。

Windows では、SDL 3 があると、PlayStation のパッドと Switch の Pro コントローラー・Joy-Con を SDL 3 で読みます。これらのパッドは、ほかのソフトに頼まれると独自の形で送るようになります（Pro コントローラーは USB では必ず）。すると Windows の汎用の読み方では、押していない方向やボタンが押されているように読めてしまうためです。

SDL 3 が無くてもビルドはでき、その時はこれらのパッドも汎用の読み方で読みます。SDL 3 は静的ライブラリーとしてビルドし、`CMAKE_PREFIX_PATH` で指定します。

```powershell
# SDL 3（https://github.com/libsdl-org/SDL/releases の SDL3-3.4.18.tar.gz を展開したフォルダーで）
cmake -S . -B build -A x64 -DSDL_SHARED=OFF -DSDL_STATIC=ON -DSDL_TESTS=OFF -DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreaded -DCMAKE_POLICY_DEFAULT_CMP0091=NEW -DCMAKE_INSTALL_PREFIX=C:/sdl3
cmake --build build --config Release
cmake --install build --config Release

# Juraic Field
cmake -S . -B build -DCMAKE_PREFIX_PATH=C:/sdl3
```

Linux では、SDL 3 があればゲーム本体もビルドされます。無ければ、ゲーム本体だけを飛ばします。SDL 3 は静的ライブラリーとしてビルドしておき、`CMAKE_PREFIX_PATH` で指定します。絵・曲・文字の読み込みに使う 1 ファイルのライブラリー（stb_image・stb_truetype・dr_flac・dr_mp3・dr_wav）は `third_party/` に入っています。

```bash
# SDL 3（https://github.com/libsdl-org/SDL/releases の SDL3-3.4.18.tar.gz を展開したフォルダーで）
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DSDL_SHARED=OFF -DSDL_STATIC=ON -DSDL_TESTS=OFF -DSDL_X11_XTEST=OFF -DCMAKE_POSITION_INDEPENDENT_CODE=ON -DCMAKE_INSTALL_PREFIX=$HOME/sdl3
cmake --build build && cmake --install build

# Juraic Field
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_PREFIX_PATH=$HOME/sdl3
cmake --build build
ctest --test-dir build --output-on-failure
./build/JuraicField
```

Ubuntu 22.04 で SDL 3 のビルドに要る開発用パッケージ: `cmake ninja-build pkg-config libasound2-dev libpulse-dev libpipewire-0.3-dev libx11-dev libxext-dev libxrandr-dev libxcursor-dev libxfixes-dev libxi-dev libxss-dev libxkbcommon-dev libwayland-dev libdecor-0-dev libdrm-dev libgbm-dev libgl1-mesa-dev libgles2-mesa-dev libegl1-mesa-dev libdbus-1-dev libudev-dev`

Linux では、ビルドするとフォント（`media/fonts`）も `fonts` にコピーされます。

| テスト | 内容 |
| --- | --- |
| `core_and_generator`（SSE版・移植版） | 乱数盤面（空洞・おじゃま・13段目を含む）でビットボードの消去・落下・得点をセル単位の参照実装と照合。逆操作の候補を v0.3.0 の全連鎖判定実装（`tests/reference/`）と照合 |
| `game_rules`・`game_independent_simulation` | 手単位のゲームの決まり（ツモ、置き方、連鎖の波、得点、おじゃまの受け渡し）をセル単位の実装と照合し、同じ記録を独立した Python のシミュレーターでも確かめる |
| `game_frames` | フレーム単位のゲーム（落下と固定のフレーム数、先行入力、置ける場所）を、測った表と総当たりの入力で確かめる |
| `game_linked_rounds` | ネット対戦の「遅れて効くおじゃま」: 2 つの席をどの順で進めても、帳簿 1 本の参照実装と毎フレーム同じになること。おじゃまが両方に残らないこと |
| `net_match_over_a_line` | 遅延・欠落・追い越しを起こす回線（プログラムの中の偽の回線）で、2 つの端が同じ対戦になること。版違いの拒否、退出、切断、再戦。決まりどおりでないデータ（部屋に入れない相手の後の次の相手、先のフレームの送りすぎ、範囲の外の遅延、時刻として成り立たない値）の扱い |
| `net_udp_on_this_machine` | 本物の UDP ソケットを、この PC の中だけ（`::1`）で使う: 長すぎるデータグラムを読み飛ばすこと、部屋に入れない相手や関係のないデータの後でも次の相手が入れること、対戦中にほかの送り主のデータグラムが効かないこと、1 フレームに読むデータグラムの数に上限があること |
| `lv50_level` | Lv50 を打たせるルールと、設定に書くレベルの番号 |
| `lv50_ex` | Lv51Ex の決まった局が `tests/fixtures` の見本と同じ手になること。先の組が見えない間だけ Lv51 の重みで打ち、見えたら戻ること |
| `lv50_weights` | `lv50/` の重みが `tests/fixtures/weights.sha256` のとおりで、各 OS のビルドと配布の定義がそのすべてを入れていること |
| `lv50_reply` | Lv50 が相手の連鎖への返しを読む時の時刻・降るおじゃま・相殺を、対局の進み方と比べる（版の違う `ways.bin` しか無い時は飛ばす） |
| `replay_files` | リプレイのファイルの読み込み: ゲームが書いたものがそのまま読めること。ネット対戦のリプレイで遅延が無い・範囲の外のもの、途中で切れたファイルを断ること |
| `ai`・`ai_match_same_result`・`ai_toko_same_result`・`ai_tune_same_result` | 対戦 AI（探索、読み、判断、時計、レベル、設定のスイッチ）と、AI のツールの自己テスト |
| `all_chain_lengths` | 1〜19連鎖 × 3/4/5色 × 余剰（0個・1個・上限・0〜上限）の228設定で生成し、全盤面を独立検証 |
| `grid_field_and_search` | 10列×18段にも使う盤面の型と探索（`generator/grid_field.h`・`grid_generator.h`）: 6列×13段で、今の盤面コアと消去・落下・得点・到達規則・逆操作の候補が一致し、試行ごとに今の探索と同じ盤面を作ること。10列×19段で、乱数盤面の消去・落下をセル単位の参照実装と照合し、隠れた19段目・負けの位置・到達規則と生成した盤面を確かめる |
| `all_chain_lengths_10x18` | 10列×18段で1〜47連鎖 × 4/5色 × 余剰（0個・1個・上限・0〜上限）と、3色の1〜47連鎖 × 余剰（0個・1個・0〜上限）で生成し、全盤面を独立検証 |
| `config_and_generation_integration` | 設定の読み取り・不正値の拒否・履歴追記・重複除外・スレッド数によらず同じ出力（10列×18段の盤面と、書き換えた盤面を独立検証が見抜くことを含む） |
| `independent_output_verification` | 同梱の生成例を独立検証 |
| GUI関連（6 本） | 設定・保存形式・再生・編集・特殊ピース・実ウィンドウでの統合検証と、その成果物の独立検証、コンソールの文字コード |

ゲーム本体には、ウィンドウを出さない自己テストがあります。

```powershell
.\build\Release\JuraicField.exe --screenshot shot.png 0        # メニューの画面を 1 枚保存して終了（BGM が鳴ることも確かめる）
.\build\Release\JuraicField.exe --screenshot shot.png 3003     # 台本どうしの対戦を保存し、リプレイで同じ結果になることを確かめる
.\build\Release\JuraicField.exe --screenshot shot.png 30008    # 偽の回線でのネット対戦: 両端とリプレイ（--check-replay と同じ再生）が同じこと、入った側が立てた側のルールで打つことを確かめる
.\build\Release\JuraicField.exe --check-replay replay.jfreplay # ウィンドウなしで各ラウンドを 1 回ずつ再生し、結果を書き出す。1.3 以降のとこの途中保存では操作中の組の位置・向き・落下の端数も照合する。不一致なら終了コード 8
```

ジェネレーターの出力は、独立した Python の検証器でも確かめられます。

```powershell
python tests/verify_output.py tests/fixtures/solutions.log --allow-extra
.\build\Release\random_19_chain.exe config.ini > generator.log
python tests/verify_output.py generator.log --allow-extra
```

## フォルダー構成

| 場所 | 内容 |
| --- | --- |
| `core/` | 盤面コア（ヘッダーのみ）: `field_bits.h`（96bitの集合）、`bit_field.h`（盤面・消去・落下・得点）、`reach.h`（到達規則）、`rng.h`（乱数） |
| `game/` | ゲームの決まり（ヘッダーのみ）: ルール、フレーム数、ツモ、操作、1 人ぶんの進行、対戦の 1 ラウンド、ネット対戦用の「遅れて効くおじゃま」 |
| `ai/` | 対戦 AI（ヘッダーのみ）: 探索、盤面の評価、読み、判断、時計、レベル、設定 |
| `play/` | ゲーム本体: 画面、音、入力、設定、リプレイ、通信。Windows の部分（Direct2D・XAudio2・Media Foundation・Win32）と Linux の部分（SDL 3、自前の描画 `raster.h`）は `#ifdef` で分かれています |
| `generator/` | 逆向きビーム探索、最後の1組の判定、全条件検査、設定、並列実行。10列×18段の盤面の型と探索（`grid_field.h`・`grid_generator.h`・`grid_runner.cpp`） |
| `app/` | CLIの入口とコンソール出力 |
| `gui/` | 盤面ジェネレーターの Windows GUI、エディター、URL出力、結果ファイル |
| `lv50/` | Lv50: ネットワークの計算、木の探索、対戦の席、重み（`net.lbin`・`net51.lbin`・`net51ex.lbin`）、操作の表（`ways.bin`） |
| `media/` | 同梱の絵と曲、その作り方の記録、Linux 版のフォント（`fonts/`） |
| `third_party/` | Linux 版が使う 1 ファイルのライブラリー（stb・dr_libs）、Windows 版が仮想のパッドに使う ViGEmClient と、そのライセンス |
| `tests/` | テスト。`tests/reference/v030_engine.h` は照合用に残した v0.3.0 のエンジン |
| `tools/` | AI どうしの対戦（`ai_match`）、1 人での探索の測定と調整（`ai_toko`・`ai_tune`）、ベンチマーク、到達規則の比較、AI の置き方の表の生成（`route_table_gen`・`route_tree_gen`）、Lv50 の操作の表の生成（`lv50_ways_gen`）、配布版の作成 |
| `examples/`・`benchmarks/` | 盤面ジェネレーターの例と、その速度の測定の記録 |
| `licenses/` | 対戦 AI で使っているコードのライセンスと著作権表示。Linux 版に入るもの（SDL 3・stb・dr_libs・BIZ UDPゴシック。SDL 3 は Windows 版にも）と、Windows 版に入る ViGEmClient のライセンス |

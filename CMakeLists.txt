cmake_minimum_required(VERSION 3.16)
project(juraic_field VERSION 1.3 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED YES)
set(CMAKE_CXX_EXTENSIONS NO)
if(MSVC)
    add_compile_options(/utf-8)
    # Do not embed checkout paths in C++/WinRT error information.
    add_compile_definitions(WINRT_NO_SOURCE_LOCATION)
    # Static runtime: the distributed executables need no extra DLL.
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
elseif(CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|AMD64|amd64")
    # core/field_bits.h uses SSE4.1; PEXT/PDEP is selected at run time.
    add_compile_options(-msse4.1 -mpopcnt)
endif()
if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU" AND CMAKE_CXX_COMPILER_VERSION VERSION_LESS 12)
    # GCC 11 makes a loop of ai/fastest.h (setUp) that runs past its end.
    add_compile_options(-fno-aggressive-loop-optimizations)
endif()

# The value of a field of the beam search (ai/build.h) once more, with the AVX-512 instructions; the programs that hold it
# choose as they start. MSVC and GCC for x64; elsewhere, and in the other programs, the plain way alone.
if(NOT CMAKE_CXX_FLAGS MATCHES "JURAIC_FORCE_PORTABLE" AND
   ((CMAKE_CXX_COMPILER_ID STREQUAL "MSVC" AND CMAKE_CXX_COMPILER_ARCHITECTURE_ID STREQUAL "x64") OR
    (CMAKE_CXX_COMPILER_ID STREQUAL "GNU" AND NOT WIN32 AND CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|AMD64|amd64")))
    add_library(juraic_wide_boards OBJECT ai/build_wide.cpp ai/build.h ai/detect.h core/bit_field.h core/field_bits.h)
    # Left out of the profile of a PGO build, which is trained on the plain way (JURAIC_BOARDS in ai/build.h): what the
    # training has not run would be compiled for size.
    if(MSVC)
        # (only where functions are made part of their callers: see the head of the file)
        target_compile_options(juraic_wide_boards PRIVATE /GL- /Zc:inline $<$<CONFIG:Release>:/arch:AVX512>)
    else()
        # (optimized in every build: otherwise small functions of the library stay in its object file under their own names)
        target_compile_options(juraic_wide_boards PRIVATE -fno-profile-generate -fno-profile-use -fno-branch-probabilities -Wno-missing-profile
            $<$<NOT:$<OR:$<CONFIG:Release>,$<CONFIG:RelWithDebInfo>,$<CONFIG:MinSizeRel>>>:-O2>)
    endif()
    add_library(juraic_avx2_boards OBJECT ai/build_wide.cpp)
    target_compile_definitions(juraic_avx2_boards PRIVATE JURAIC_WIDE2=1)
    if(MSVC)
        target_compile_options(juraic_avx2_boards PRIVATE /GL- /Zc:inline $<$<CONFIG:Release>:/arch:AVX2>)
    else()
        target_compile_options(juraic_avx2_boards PRIVATE -O2 -fno-profile-generate -fno-profile-use
            -fno-branch-probabilities -Wno-missing-profile)
    endif()
endif()
function(juraic_use_wide_boards target)
    if(TARGET juraic_wide_boards)
        target_sources(${target} PRIVATE $<TARGET_OBJECTS:juraic_wide_boards>)
        target_sources(${target} PRIVATE $<TARGET_OBJECTS:juraic_avx2_boards>)
        target_compile_definitions(${target} PRIVATE JURAIC_BUILD_WIDE=1)
    endif()
endfunction()
# A test once more by the plain way (ai/build.h, JURAIC_BOARDS), on a processor that would take the other.
function(juraic_test_plain_boards name)
    if(TARGET juraic_wide_boards)
        add_test(NAME ${name}_plain_boards COMMAND ${ARGN})
        set_tests_properties(${name}_plain_boards PROPERTIES ENVIRONMENT "JURAIC_BOARDS=plain")
    endif()
endfunction()

# The engine: bitboard core (header only) and the generator.
add_library(juraic_engine STATIC
    generator/generator.cpp
    generator/runner.cpp
    generator/grid_runner.cpp
    generator/generator.h
    generator/grid_field.h generator/grid_generator.h generator/run_loop.h
    core/field_bits.h core/bit_field.h core/reach.h core/rng.h
    app/console_output.h)
find_package(Threads REQUIRED)
target_link_libraries(juraic_engine PUBLIC Threads::Threads)

add_executable(random_19_chain app/main.cpp)
target_link_libraries(random_19_chain PRIVATE juraic_engine)
if(MINGW)
    target_link_options(random_19_chain PRIVATE -municode)
endif()

if(WIN32)
    enable_language(RC)
    add_executable(juraic_generator_gui WIN32 gui/generator_gui.cpp gui/generator_gui.rc)
    set_target_properties(juraic_generator_gui PROPERTIES OUTPUT_NAME JuraicFieldGenerator)
    target_link_libraries(juraic_generator_gui PRIVATE juraic_engine comctl32 comdlg32 shell32 ole32 gdi32 user32)
    if(MSVC)
        target_link_options(juraic_generator_gui PRIVATE "/MANIFEST:EMBED" "/MANIFESTINPUT:${CMAKE_CURRENT_SOURCE_DIR}/gui/generator_gui.manifest")
    endif()
    if(MINGW)
        target_link_options(juraic_generator_gui PRIVATE -municode -static -static-libgcc -static-libstdc++)
    endif()
endif()

if(MSVC)
    # The playable game (Direct2D, XAudio2). One self-contained executable.
    add_executable(juraic_field_game WIN32 play/main.cpp play/session.h play/view.h play/view_state.h play/canvas.h play/gfx.h play/gfx_d2d.h play/audio.h play/media.h play/settings.h play/pad.h play/input.h play/replay.h play/net.h play/udp.h play/netplay.h play/realgame_win.h play/realgame_read.h play/realgame_follow.h play/realgame_drive.h play/realgame_capture_win.h play/realgame_pad_win.h play/realgame_film.h play/realgame_topfilm.h play/realgame_log.h play/realgame_menu.h play/realgame_character.h play/realgame_pace.h play/start_beat.h game/link.h)
    set_target_properties(juraic_field_game PROPERTIES OUTPUT_NAME JuraicField)
    target_link_libraries(juraic_field_game PRIVATE juraic_engine d2d1 dwrite windowscodecs xaudio2 mfplat mfreadwrite mfuuid ole32 shell32 comdlg32 user32 windowsapp xinput ws2_32 d3d11 dxgi dwmapi winmm)
    # The pad the mode of the real game presses 2P with: the client of the driver ViGEmBus (third_party/ViGEmClient, MIT).
    add_library(vigem_client STATIC third_party/ViGEmClient/src/ViGEmClient.cpp)
    target_include_directories(vigem_client PUBLIC third_party/ViGEmClient/include PRIVATE third_party/ViGEmClient/src)
    target_link_libraries(vigem_client PUBLIC setupapi)
    target_link_libraries(juraic_field_game PRIVATE vigem_client)
    # The parts of that mode for finding faults (play/realgame_win.h): the record of each reading, a table read from
    # realgame_layout.txt, the key S that saves a picture of the real game, and the counters on the screen of the mode.
    # With them, the watch over the window's thread (play/stall_win.h): where every thread is when the window stops
    # answering, named from the PDB built next to the program.
    option(JURAIC_REALGAME_DEBUG "Build the parts of the mode of the real game for finding faults" OFF)
    option(JURAIC_REALGAME_MEMORY "Read offline 2P fields from a read-only process handle" ON)
    if(JURAIC_REALGAME_MEMORY)
        target_compile_definitions(juraic_field_game PRIVATE JURAIC_REALGAME_MEMORY=1)
        # (play/main.cpp with the memory-first play in it has more sections than an object file holds otherwise)
        if(MSVC)
            target_compile_options(juraic_field_game PRIVATE /bigobj)
        endif()
        target_sources(juraic_field_game PRIVATE play/realgame_memory.h play/realgame_memory_win.h
            play/memory/runtime14_win.h play/memory/sample14.h play/memory/service14.h)
    endif()
    if(JURAIC_REALGAME_DEBUG)
        target_sources(juraic_field_game PRIVATE play/stall_win.h)
        target_compile_definitions(juraic_field_game PRIVATE JURAIC_REALGAME_DEBUG=1)
        target_compile_options(juraic_field_game PRIVATE /Zi)
        target_link_options(juraic_field_game PRIVATE /DEBUG /OPT:REF /OPT:ICF)
        target_link_libraries(juraic_field_game PRIVATE dbghelp)
    endif()
    # The pads of Sony and Nintendo are read through SDL 3 (play/pad.h), built as a static library and found by
    # CMAKE_PREFIX_PATH. Without it they are read as raw controllers of Windows, as every pad other than Xbox pads.
    find_package(SDL3 CONFIG)
    if(SDL3_FOUND)
        target_compile_definitions(juraic_field_game PRIVATE JURAIC_PADS_SDL)
        target_link_libraries(juraic_field_game PRIVATE SDL3::SDL3)
    else()
        message(WARNING "SDL3 was not found: the game reads the pads of Sony and Nintendo as raw controllers of Windows")
    endif()
elseif(ANDROID)
    # The game for Android: the shared library "main" that the activity of SDL loads (android/), and SDL 3 built from
    # its sources (JURAIC_SDL_SOURCE: an unpacked release of SDL). The pictures, the music and the font are assets of
    # the APK (android/app/build.gradle).
    set(SDL_SHARED ON CACHE BOOL "" FORCE)
    set(SDL_STATIC OFF CACHE BOOL "" FORCE)
    set(SDL_TEST_LIBRARY OFF CACHE BOOL "" FORCE)
    add_subdirectory("${JURAIC_SDL_SOURCE}" sdl)
    add_library(juraic_field_game SHARED play/main.cpp play/third_party_impl.cpp play/session.h play/view.h play/view_state.h play/canvas.h
                play/gfx.h play/gfx_soft.h play/raster.h play/platform_sdl.h play/pad_sdl.h play/keys.h play/keyboard.h play/audio.h
                play/media.h play/settings.h play/input.h play/replay.h play/net.h play/udp.h play/netplay.h play/start_beat.h game/link.h)
    set_target_properties(juraic_field_game PROPERTIES OUTPUT_NAME main)
    target_link_libraries(juraic_field_game PRIVATE juraic_engine SDL3::SDL3)
else()
    # The playable game elsewhere: SDL 3 (built as a static library and found by CMAKE_PREFIX_PATH, or installed),
    # the libraries of one file in third_party/, a drawing engine of its own (play/raster.h).
    find_package(SDL3 CONFIG)
    if(SDL3_FOUND)
        add_executable(juraic_field_game play/main.cpp play/third_party_impl.cpp play/session.h play/view.h play/view_state.h play/canvas.h
                       play/gfx.h play/gfx_soft.h play/raster.h play/platform_sdl.h play/pad_sdl.h play/keys.h play/keyboard.h play/audio.h
                       play/media.h play/settings.h play/input.h play/replay.h play/net.h play/udp.h play/netplay.h play/start_beat.h game/link.h)
        set_target_properties(juraic_field_game PROPERTIES OUTPUT_NAME JuraicField)
        target_link_libraries(juraic_field_game PRIVATE juraic_engine SDL3::SDL3)
        if(APPLE)
            # An application bundle of macOS: the files that come with the game in its Resources (play/platform_sdl.h,
            # programFolders).
            set_target_properties(juraic_field_game PROPERTIES MACOSX_BUNDLE TRUE MACOSX_BUNDLE_BUNDLE_NAME "Juraic Field"
                MACOSX_BUNDLE_GUI_IDENTIFIER "io.github.nikque.juraicfield" MACOSX_BUNDLE_BUNDLE_VERSION "${PROJECT_VERSION}"
                MACOSX_BUNDLE_SHORT_VERSION_STRING "${PROJECT_VERSION}" MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_SOURCE_DIR}/play/Info.plist.in")
            set(game_files "$<TARGET_BUNDLE_CONTENT_DIR:juraic_field_game>/Resources")
        else()
            set(game_files "$<TARGET_FILE_DIR:juraic_field_game>")
        endif()
    else()
        message(STATUS "SDL3 was not found: the game is not built (the engine, the tools and the tests are)")
    endif()
endif()

if(TARGET juraic_field_game)
    target_sources(juraic_field_game PRIVATE ai/picture_proof.h ai/picture_search.h)
    juraic_use_wide_boards(juraic_field_game)
endif()

# Lv50 (lv50/): the AI of a neural network and a tree search, in the matches of the game on every system, and in the mode
# of the real game on Windows. x64 (the fastest instructions the processor has, chosen as it starts) or arm64.
option(JURAIC_NET_SEAT "Build Lv50 into the game" ON)
if(JURAIC_NET_SEAT AND TARGET juraic_field_game)
    target_sources(juraic_field_game PRIVATE play/lv50.h play/lv50_engine.h play/lv50_engine.cpp play/lv50_gate.h play/lv50_lend.h play/free_memory.h)
    target_compile_definitions(juraic_field_game PRIVATE JURAIC_NET_SEAT=1 LV50_INT8=1)
    target_include_directories(juraic_field_game PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}" "${CMAKE_CURRENT_SOURCE_DIR}/lv50")
    if(WIN32 AND JURAIC_REALGAME_MEMORY)
        target_sources(juraic_field_game PRIVATE play/lv50_seat.h play/lv50_seat.cpp play/lv50_check_game.h play/memory/primary_net_seat14.h)
    endif()
    if(MSVC)
        target_link_options(juraic_field_game PRIVATE /STACK:8388608)
        # The sums of the net in a file of their own, always compiled for speed and left out of the profile: link.exe compiles
        # for speed only the functions that make up nearly all of what the training ran, and these alone would be that, with
        # the search and the replies left to be compiled for size (lv50/net/lnet.h, engineOf).
        target_sources(juraic_field_game PRIVATE lv50/net/lnet_kernels.cpp)
        target_compile_definitions(juraic_field_game PRIVATE LV50_KERNELS_APART=1)
        set_source_files_properties(lv50/net/lnet_kernels.cpp PROPERTIES COMPILE_OPTIONS "/GL-")
    else()
        # (the same numbers on every machine: a product and a sum are not made into one operation. GCC: at -O3 this file
        # takes many minutes and gigabytes; its heavy loops are written with the instructions themselves)
        set_source_files_properties(play/lv50_engine.cpp PROPERTIES COMPILE_OPTIONS
            "-ffp-contract=off;$<$<AND:$<CXX_COMPILER_ID:GNU>,$<NOT:$<CONFIG:Debug>>>:-O2>")
    endif()
    # Its weights and its table of the ways, next to the game (Android: assets of the APK, android/app/build.gradle).
    if(NOT ANDROID)
        if(NOT DEFINED game_files)
            set(game_files "$<TARGET_FILE_DIR:juraic_field_game>")
        endif()
        # The headless check may run outside the source tree.
        file(GLOB lv51_sample CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/lv51-match.txt")
        if(lv51_sample)
            add_custom_command(TARGET juraic_field_game POST_BUILD
                COMMAND ${CMAKE_COMMAND} -E make_directory "${game_files}/tests/fixtures"
                COMMAND ${CMAKE_COMMAND} -E copy_if_different "${lv51_sample}" "${game_files}/tests/fixtures"
                VERBATIM)
        endif()
    endif()
endif()

if(TARGET juraic_field_game AND NOT ANDROID)
    if(NOT DEFINED game_files)
        set(game_files "$<TARGET_FILE_DIR:juraic_field_game>")
    endif()
    add_custom_command(TARGET juraic_field_game POST_BUILD
        COMMAND ${CMAKE_COMMAND} "-Ddestination=${game_files}" "-Dnet=${JURAIC_NET_SEAT}" "-Dbundle=${APPLE}"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tools/game_assets.cmake"
        VERBATIM)
endif()

# Matches between AIs without a screen (ai/, play/replay.h).
add_executable(ai_match tools/ai_match.cpp ai/agents.h ai/level.h ai/tactics.h ai/pace.h ai/exchange.h ai/gaze.h ai/value.h ai/agent.h ai/build.h ai/duel.h ai/observe.h ai/input.h play/replay.h play/settings.h)
target_link_libraries(ai_match PRIVATE Threads::Threads)
juraic_use_wide_boards(ai_match)
add_executable(ai_match_audit EXCLUDE_FROM_ALL tools/ai_match.cpp)
target_compile_definitions(ai_match_audit PRIVATE JURAIC_COUNT_COMPONENTS)
target_link_libraries(ai_match_audit PRIVATE Threads::Threads)
# One player by the beam search: how large a chain, how fast.
add_executable(ai_toko tools/ai_toko.cpp tools/toko_game.h ai/build.h ai/detect.h ai/params.h)
target_link_libraries(ai_toko PRIVATE Threads::Threads)
juraic_use_wide_boards(ai_toko)
# A saved picture of the real game's window read with a table (play/realgame_read.h).
add_executable(realgame_read tools/realgame_read.cpp play/realgame_read.h)
# Speed and success rate of the search on the 10 x 19 field.
add_executable(grid_bench tools/grid_bench.cpp)
target_link_libraries(grid_bench PRIVATE juraic_engine)
# Tuning of the weights with one player.
add_executable(ai_tune tools/ai_tune.cpp tools/toko_game.h ai/build.h ai/detect.h ai/params.h)
target_link_libraries(ai_tune PRIVATE Threads::Threads)
juraic_use_wide_boards(ai_tune)
# The tables of the ways from the spawn (ai/route_table.h).
add_executable(route_table_gen tools/route_table_gen.cpp tools/route_table_whole.h ai/route_table.h ai/route_tables.h)
add_executable(route_tree_gen tools/route_tree_gen.cpp tools/route_tree.h)
target_link_libraries(route_tree_gen PRIVATE Threads::Threads)
add_executable(route_compare tools/route_compare.cpp)
target_include_directories(route_compare PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(route_compare PRIVATE Threads::Threads)
add_executable(route_float tools/route_float.cpp)
target_link_libraries(route_float PRIVATE Threads::Threads)
# The table of the ways of Lv50 (lv50/net/way_table.h).
add_executable(lv50_ways_gen tools/lv50_ways_gen.cpp lv50/net/way_search.h lv50/net/way_table.h ai/fastest.h ai/route_table.h)
target_include_directories(lv50_ways_gen PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}" "${CMAKE_CURRENT_SOURCE_DIR}/lv50")
target_compile_definitions(lv50_ways_gen PRIVATE JURAIC_WAYS_GEN=1 JURAIC_NET_SEAT=1)
target_link_libraries(lv50_ways_gen PRIVATE Threads::Threads)

include(CTest)

if(BUILD_TESTING)
    # Lv50 in the list of the levels and the curve of its win chance (play/lv50.h). (Its play: --check-lv50 of the game.)
    if(JURAIC_NET_SEAT)
        add_executable(lv50_level_tests tests/lv50_level_tests.cpp play/lv50.h play/lv50_threads.h play/free_memory.h play/settings.h play/level_ex.h)
        target_include_directories(lv50_level_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
        target_compile_definitions(lv50_level_tests PRIVATE JURAIC_NET_SEAT=1)
        add_test(NAME lv50_level COMMAND lv50_level_tests)
        add_executable(lv50_match_tests tests/lv50_level_tests.cpp play/lv50_engine.cpp)
        target_include_directories(lv50_match_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_CURRENT_SOURCE_DIR}/lv50)
        target_compile_definitions(lv50_match_tests PRIVATE JURAIC_NET_SEAT=1 LV50_INT8=1 JURAIC_MIXED_TEST=1)
        target_link_libraries(lv50_match_tests PRIVATE Threads::Threads)
        juraic_use_wide_boards(lv50_match_tests)
        if(MSVC)
            target_link_options(lv50_match_tests PRIVATE /STACK:8388608)
        endif()
        add_test(NAME lv50_match COMMAND lv50_match_tests "${CMAKE_CURRENT_SOURCE_DIR}")
        juraic_test_plain_boards(lv50_match lv50_match_tests "${CMAKE_CURRENT_SOURCE_DIR}")
        # What a thread remembers, large or small, and the sizes of a seat: the answers stay the same.
        add_test(NAME lv50_remember COMMAND lv50_match_tests --weights "${CMAKE_CURRENT_SOURCE_DIR}")
        # Lv51Ex and how it goes over to Lv51 and back, in rounds that are the same on every machine.
        add_test(NAME lv50_ex COMMAND lv50_match_tests --ex "${CMAKE_CURRENT_SOURCE_DIR}")
        # The files of the weights: the right ones, and named wherever the files of the game are (tests/lv50_weights.cmake).
        add_test(NAME lv50_weights COMMAND ${CMAKE_COMMAND} "-DGAME=${game_files}" -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/lv50_weights.cmake")
        # The weights for every pair to come, when they or their memory cannot be had (lv50/real/think_room.h).
        add_executable(lv50_far_tests tests/lv50_far_tests.cpp lv50/real/think_room.h lv50/real/net_seat.h)
        target_include_directories(lv50_far_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_CURRENT_SOURCE_DIR}/lv50)
        target_compile_definitions(lv50_far_tests PRIVATE JURAIC_NET_SEAT=1)
        target_link_libraries(lv50_far_tests PRIVATE Threads::Threads)
        if(MSVC)
            target_link_options(lv50_far_tests PRIVATE /STACK:8388608)
        endif()
        if(NOT MSVC) # (as play/lv50_engine.cpp)
            set_source_files_properties(tests/lv50_far_tests.cpp PROPERTIES COMPILE_OPTIONS
                "-ffp-contract=off;$<$<AND:$<CXX_COMPILER_ID:GNU>,$<NOT:$<CONFIG:Debug>>>:-O2>")
        endif()
        add_test(NAME lv50_far COMMAND lv50_far_tests "${CMAKE_CURRENT_SOURCE_DIR}/lv50")
        # The mark "dies wherever it is placed", told by the columns known to come to the weights that were taught so (lv50/net/feat_impl.h).
        add_executable(lv50_fatal_tests tests/lv50_fatal_tests.cpp lv50/net/feat_impl.h lv50/net/lnet.h lv50/real/think_room.h)
        target_include_directories(lv50_fatal_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_CURRENT_SOURCE_DIR}/lv50)
        target_compile_definitions(lv50_fatal_tests PRIVATE JURAIC_NET_SEAT=1)
        target_link_libraries(lv50_fatal_tests PRIVATE Threads::Threads)
        if(MSVC)
            target_link_options(lv50_fatal_tests PRIVATE /STACK:8388608)
        else() # (as play/lv50_engine.cpp)
            set_source_files_properties(tests/lv50_fatal_tests.cpp PROPERTIES COMPILE_OPTIONS
                "-ffp-contract=off;$<$<AND:$<CXX_COMPILER_ID:GNU>,$<NOT:$<CONFIG:Debug>>>:-O2>")
        endif()
        add_test(NAME lv50_fatal COMMAND lv50_fatal_tests "${CMAKE_CURRENT_SOURCE_DIR}/lv50")
        # When its large memory is given back (play/lv50_lend.h). (With its network: --check-lv50-match of the game.)
        add_executable(lv50_lend_tests tests/lv50_lend_tests.cpp play/lv50_lend.h)
        target_include_directories(lv50_lend_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_CURRENT_SOURCE_DIR}/lv50)
        target_link_libraries(lv50_lend_tests PRIVATE Threads::Threads)
        if(NOT MSVC) # (as play/lv50_engine.cpp)
            set_source_files_properties(tests/lv50_lend_tests.cpp PROPERTIES COMPILE_OPTIONS
                "-ffp-contract=off;$<$<AND:$<CXX_COMPILER_ID:GNU>,$<NOT:$<CONFIG:Debug>>>:-O2>")
        endif()
        add_test(NAME lv50_lend COMMAND lv50_lend_tests "${CMAKE_CURRENT_SOURCE_DIR}/lv50")
        # Its reading of an answer to a chain against the rounds of the engine (lv50/net/reply.h).
        add_executable(lv50_reply_tests tests/lv50_reply_tests.cpp lv50/net/reply.h lv50/net/reply_beam.h lv50/net/beam.h)
        target_include_directories(lv50_reply_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_CURRENT_SOURCE_DIR}/lv50)
        target_compile_definitions(lv50_reply_tests PRIVATE JURAIC_NET_SEAT=1)
        target_link_libraries(lv50_reply_tests PRIVATE Threads::Threads)
        juraic_use_wide_boards(lv50_reply_tests)
        if(MSVC)
            target_link_options(lv50_reply_tests PRIVATE /STACK:8388608)
        else()
            set_source_files_properties(tests/lv50_reply_tests.cpp PROPERTIES COMPILE_OPTIONS
                "$<$<AND:$<CXX_COMPILER_ID:GNU>,$<NOT:$<CONFIG:Debug>>>:-O2>")
        endif()
        add_test(NAME lv50_reply COMMAND lv50_reply_tests ${CMAKE_CURRENT_SOURCE_DIR}/lv50)
        set_tests_properties(lv50_reply PROPERTIES SKIP_RETURN_CODE 77)
        juraic_test_plain_boards(lv50_reply lv50_reply_tests ${CMAKE_CURRENT_SOURCE_DIR}/lv50)
        if(TEST lv50_reply_plain_boards)
            set_tests_properties(lv50_reply_plain_boards PROPERTIES SKIP_RETURN_CODE 77)
        endif()
        # The other player's pair in the air as Lv50 reads it, against games of the engine.
        add_executable(lv50_rival_tests tests/lv50_rival_tests.cpp lv50/net/world_impl.h lv50/net/feat_impl.h lv50/net/search_impl.h lv50/real/net_seat.h)
        target_include_directories(lv50_rival_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}" "${CMAKE_CURRENT_SOURCE_DIR}/lv50")
        target_compile_definitions(lv50_rival_tests PRIVATE JURAIC_NET_SEAT=1)
        target_link_libraries(lv50_rival_tests PRIVATE Threads::Threads)
        if(WIN32 AND JURAIC_REALGAME_MEMORY) # (and through the samples of the real game)
            target_sources(lv50_rival_tests PRIVATE lv50/real/real_world.h lv50/real/real_source.h play/lv50_check_game.h)
            target_compile_definitions(lv50_rival_tests PRIVATE JURAIC_REALGAME_MEMORY=1)
        endif()
        if(NOT MSVC) # (as play/lv50_engine.cpp)
            set_source_files_properties(tests/lv50_rival_tests.cpp PROPERTIES COMPILE_OPTIONS
                "-ffp-contract=off;$<$<AND:$<CXX_COMPILER_ID:GNU>,$<NOT:$<CONFIG:Debug>>>:-O2>")
        endif()
        add_test(NAME lv50_rival COMMAND lv50_rival_tests "${CMAKE_CURRENT_SOURCE_DIR}/lv50")
        if(WIN32 AND JURAIC_REALGAME_MEMORY)
            # The additional reads of the real game, from the samples to the roots of the tree.
            add_executable(lv50_reads_tests tests/lv50_reads_tests.cpp lv50/real/net_seat.h lv50/real/real_world.h lv50/real/real_source.h play/lv50_check_game.h)
            target_include_directories(lv50_reads_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}" "${CMAKE_CURRENT_SOURCE_DIR}/lv50")
            target_compile_definitions(lv50_reads_tests PRIVATE JURAIC_NET_SEAT=1 JURAIC_REALGAME_MEMORY=1)
            target_link_libraries(lv50_reads_tests PRIVATE Threads::Threads)
            add_test(NAME lv50_reads COMMAND lv50_reads_tests "${CMAKE_CURRENT_SOURCE_DIR}/lv50")
            # The world of those samples begun anew: rows that did not come, a round joined on its way.
            add_executable(lv50_anew_tests tests/lv50_anew_tests.cpp tests/pairs_beyond_tests.h lv50/real/real_world.h play/memory/primary_play14.h play/memory/primary_madeup14.h)
            target_include_directories(lv50_anew_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}" "${CMAKE_CURRENT_SOURCE_DIR}/lv50")
            target_compile_definitions(lv50_anew_tests PRIVATE JURAIC_NET_SEAT=1 JURAIC_REALGAME_MEMORY=1)
            target_link_libraries(lv50_anew_tests PRIVATE Threads::Threads)
            add_test(NAME lv50_anew COMMAND lv50_anew_tests)
            # The seat in the mode of the real game: a round joined on its way, the opening (play/memory/primary_net_seat14.h).
            add_executable(lv50_realgame_tests tests/lv50_realgame_tests.cpp lv50/real/net_seat.h lv50/real/real_world.h lv50/real/real_source.h play/memory/primary_net_seat14.h play/lv50_check_game.h)
            target_include_directories(lv50_realgame_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}" "${CMAKE_CURRENT_SOURCE_DIR}/lv50")
            target_compile_definitions(lv50_realgame_tests PRIVATE JURAIC_NET_SEAT=1 JURAIC_REALGAME_MEMORY=1)
            target_link_libraries(lv50_realgame_tests PRIVATE Threads::Threads)
            add_test(NAME lv50_realgame COMMAND lv50_realgame_tests "${CMAKE_CURRENT_SOURCE_DIR}/lv50")
        endif()
        # Whether the other player is lost whatever is played, and the placements that clear nothing (lv50/real/last_moves.h).
        add_executable(lv50_last_moves_tests tests/lv50_last_moves_tests.cpp lv50/real/last_moves.h lv50/real/net_seat.h play/lv50_engine.h play/lv50_gate.h)
        target_include_directories(lv50_last_moves_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}" "${CMAKE_CURRENT_SOURCE_DIR}/lv50")
        target_compile_definitions(lv50_last_moves_tests PRIVATE JURAIC_NET_SEAT=1)
        target_link_libraries(lv50_last_moves_tests PRIVATE Threads::Threads)
        if(NOT MSVC) # (as play/lv50_engine.cpp)
            set_source_files_properties(tests/lv50_last_moves_tests.cpp PROPERTIES COMPILE_OPTIONS
                "-ffp-contract=off;$<$<AND:$<CXX_COMPILER_ID:GNU>,$<NOT:$<CONFIG:Debug>>>:-O2>")
        endif()
        add_test(NAME lv50_last_moves COMMAND lv50_last_moves_tests "${CMAKE_CURRENT_SOURCE_DIR}/lv50")
        set_tests_properties(lv50_last_moves PROPERTIES SKIP_RETURN_CODE 77)
        # Whether the own seat is lost whatever it plays: every way of the positions said to be is played out.
        add_executable(lv50_own_loss_tests tests/lv50_own_loss_tests.cpp lv50/real/last_moves.h)
        target_include_directories(lv50_own_loss_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}" "${CMAKE_CURRENT_SOURCE_DIR}/lv50")
        target_compile_definitions(lv50_own_loss_tests PRIVATE JURAIC_NET_SEAT=1)
        target_link_libraries(lv50_own_loss_tests PRIVATE Threads::Threads)
        if(NOT MSVC)
            set_source_files_properties(tests/lv50_own_loss_tests.cpp PROPERTIES COMPILE_OPTIONS
                "-ffp-contract=off;$<$<AND:$<CXX_COMPILER_ID:GNU>,$<NOT:$<CONFIG:Debug>>>:-O2>")
        endif()
        add_test(NAME lv50_own_loss COMMAND lv50_own_loss_tests "${CMAKE_CURRENT_SOURCE_DIR}/lv50")
        set_tests_properties(lv50_own_loss PROPERTIES SKIP_RETURN_CODE 77)
        # The other player's pair in the air, read from where it is.
        add_executable(lv50_rival_now_tests tests/lv50_rival_now_tests.cpp lv50/net/rival_reach.h lv50/net/search_impl.h lv50/real/button_plan.h)
        target_include_directories(lv50_rival_now_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}" "${CMAKE_CURRENT_SOURCE_DIR}/lv50")
        target_compile_definitions(lv50_rival_now_tests PRIVATE JURAIC_NET_SEAT=1)
        target_link_libraries(lv50_rival_now_tests PRIVATE Threads::Threads)
        if(NOT MSVC) # (as play/lv50_engine.cpp)
            set_source_files_properties(tests/lv50_rival_now_tests.cpp PROPERTIES COMPILE_OPTIONS
                "-ffp-contract=off;$<$<AND:$<CXX_COMPILER_ID:GNU>,$<NOT:$<CONFIG:Debug>>>:-O2>")
        endif()
        add_test(NAME lv50_rival_now COMMAND lv50_rival_now_tests "${CMAKE_CURRENT_SOURCE_DIR}/lv50")
        # The tree: what its nodes count adds up after every search, by one thread and by several, in tables that are soon full.
        add_executable(lv50_tree_tests tests/lv50_tree_tests.cpp lv50/net/search_impl.h lv50/net/crew.h)
        target_include_directories(lv50_tree_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}" "${CMAKE_CURRENT_SOURCE_DIR}/lv50")
        target_compile_definitions(lv50_tree_tests PRIVATE JURAIC_NET_SEAT=1)
        target_link_libraries(lv50_tree_tests PRIVATE Threads::Threads)
        if(MSVC)
            target_link_options(lv50_tree_tests PRIVATE /STACK:8388608)
        else() # (as play/lv50_engine.cpp)
            set_source_files_properties(tests/lv50_tree_tests.cpp PROPERTIES COMPILE_OPTIONS
                "-ffp-contract=off;$<$<AND:$<CXX_COMPILER_ID:GNU>,$<NOT:$<CONFIG:Debug>>>:-O2>")
        endif()
        add_test(NAME lv50_tree COMMAND lv50_tree_tests "${CMAKE_CURRENT_SOURCE_DIR}/lv50")
        # The tool that makes the table of the ways: how it plays a way again, and its check.
        add_executable(lv50_ways_gen_tests tests/lv50_ways_gen_tests.cpp)
        target_compile_definitions(lv50_ways_gen_tests PRIVATE JURAIC_NET_SEAT=1)
        target_include_directories(lv50_ways_gen_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_CURRENT_SOURCE_DIR}/lv50)
        target_link_libraries(lv50_ways_gen_tests PRIVATE Threads::Threads)
        if(MSVC)
            target_link_options(lv50_ways_gen_tests PRIVATE /STACK:8388608)
        endif()
        add_test(NAME lv50_ways_gen COMMAND lv50_ways_gen_tests "${CMAKE_CURRENT_SOURCE_DIR}/lv50")
        # lv50/ways.bin is a table of this source: ways drawn at random are searched again, and such of pairs in the 13th row under
        # pieces of the 14th.
        add_test(NAME lv50_ways COMMAND lv50_ways_gen check "${CMAKE_CURRENT_SOURCE_DIR}/lv50/ways.bin" 2 6000 1)
        add_test(NAME lv50_ways_floats COMMAND lv50_ways_gen check "${CMAKE_CURRENT_SOURCE_DIR}/lv50/ways.bin" 2 3000 1 floats)
    endif()
    # Bitboard core and generator against cell-by-cell references, once with
    # the SSE implementation and once with the portable 64-bit one.
    add_executable(core_tests tests/core_tests.cpp)
    target_link_libraries(core_tests PRIVATE juraic_engine)
    add_test(NAME core_and_generator COMMAND core_tests)
    add_executable(core_tests_portable tests/core_tests.cpp generator/generator.cpp generator/runner.cpp generator/grid_runner.cpp)
    target_compile_definitions(core_tests_portable PRIVATE JURAIC_FORCE_PORTABLE)
    target_link_libraries(core_tests_portable PRIVATE Threads::Threads)
    add_test(NAME core_and_generator_portable COMMAND core_tests_portable)
    # The field of any size and the template search: against the 6 x 13 engine
    # and against a cell-by-cell reference on 10 x 19.
    add_executable(grid_tests tests/grid_tests.cpp)
    target_link_libraries(grid_tests PRIVATE juraic_engine)
    add_test(NAME grid_field_and_search COMMAND grid_tests)

    # Move-level game rules (game/): cell-by-cell checks, and a log that the
    # independent Python simulator replays.
    add_executable(game_tests tests/game_tests.cpp)
    add_test(NAME game_rules COMMAND game_tests "${CMAKE_CURRENT_BINARY_DIR}/game-test.log")
    # Frame-by-frame game: measured frame tables, agreement with the move level,
    # and what the controller can reach.
    add_executable(frame_tests tests/frame_tests.cpp play/start_beat.h)
    add_test(NAME game_frames COMMAND frame_tests)
    add_executable(pair_rules_tests tests/pair_rules_tests.cpp)
    add_test(NAME pair_rules COMMAND pair_rules_tests)
    add_executable(link_tests tests/link_tests.cpp game/link.h)
    add_test(NAME game_linked_rounds COMMAND link_tests)
    # The drawing engine of the systems without Direct2D: a filled shape painted a row at a time and pixel by pixel.
    add_executable(raster_tests tests/raster_tests.cpp play/raster.h play/canvas.h)
    add_test(NAME game_raster COMMAND raster_tests)
    add_executable(net_tests tests/net_tests.cpp play/net.h play/netplay.h game/link.h)
    add_test(NAME net_match_over_a_line COMMAND net_tests)
    add_executable(replay_tests tests/replay_tests.cpp play/replay.h play/settings.h)
    add_test(NAME replay_files COMMAND replay_tests)
    # Toko of the game: going back a move (play/session.h, Toko).
    add_executable(toko_tests tests/toko_tests.cpp play/session.h)
    target_link_libraries(toko_tests PRIVATE Threads::Threads)
    if(WIN32)
        target_link_libraries(toko_tests PRIVATE ws2_32)
    endif()
    add_test(NAME game_toko_undo COMMAND toko_tests)
    # The seating of an AI in a match of the game: the time of its choice (play/session.h, Versus::seat).
    add_executable(session_tests tests/session_tests.cpp play/session.h)
    target_link_libraries(session_tests PRIVATE Threads::Threads)
    if(WIN32)
        target_link_libraries(session_tests PRIVATE ws2_32)
    endif()
    # (a replay of tests/fixtures/replays played as --check-replay-expected plays it)
    target_compile_definitions(session_tests PRIVATE JURAIC_REPLAY_FIXTURES="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/replays")
    add_test(NAME game_seat_budget COMMAND session_tests)
    # The UDP line with sockets of this machine alone (the host listens at ::1).
    add_executable(udp_tests tests/udp_tests.cpp play/udp.h play/net.h game/link.h)
    if(WIN32)
        target_link_libraries(udp_tests PRIVATE ws2_32)
    endif()
    add_test(NAME net_udp_on_this_machine COMMAND udp_tests)
    # What a player's machine takes from a server of Juraic Arena, the server played at 127.0.0.1.
    add_executable(arena_tests tests/arena_tests.cpp play/arena_play.h play/arena/tcp.h play/arena/follow.h play/arena/rules_text.h)
    target_link_libraries(arena_tests PRIVATE Threads::Threads)
    if(WIN32)
        target_link_libraries(arena_tests PRIVATE ws2_32)
    endif()
    add_test(NAME arena_lines_on_this_machine COMMAND arena_tests)
    # The files the game writes whole or not at all: on Android those that come with it, copied out of the APK.
    add_executable(game_files_tests tests/game_files_tests.cpp play/game_files.h)
    add_test(NAME game_files_written_whole COMMAND game_files_tests)
    # The pictures and the music read outside Windows (play/media_decode.h), the libraries built in the test.
    add_executable(media_decode_tests tests/media_decode_tests.cpp play/media_decode.h)
    target_compile_definitions(media_decode_tests PRIVATE JURAIC_MEDIA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/media")
    add_test(NAME media_read_in_parts COMMAND media_decode_tests)
    # Versus AI (ai/).
    add_executable(ai_tests tests/ai_tests.cpp ai/observe.h ai/duel.h ai/input.h ai/detect.h ai/params.h ai/build.h ai/gaze.h ai/value.h ai/exchange.h ai/pace.h ai/tactics.h ai/level.h)
target_link_libraries(ai_tests PRIVATE Threads::Threads)
    juraic_use_wide_boards(ai_tests)
    # (the tests keep many agents in one function: more than the megabyte a thread has on Windows; as much as elsewhere)
    if(MSVC)
        target_link_options(ai_tests PRIVATE /STACK:8388608)
    endif()
    add_test(NAME ai COMMAND ai_tests)
    add_executable(crew_tests tests/crew_tests.cpp ai/build.h)
    target_link_libraries(crew_tests PRIVATE Threads::Threads)
    juraic_use_wide_boards(crew_tests)
    add_test(NAME ai_crew_threads COMMAND crew_tests)
    # The value of a field with the AVX-512 instructions against the plain way (ai/build_wide.cpp).
    add_executable(wide_tests tests/wide_tests.cpp ai/build.h)
    target_link_libraries(wide_tests PRIVATE Threads::Threads)
    juraic_use_wide_boards(wide_tests)
    add_test(NAME ai_wide_boards COMMAND wide_tests)
    if(TARGET juraic_wide_boards)
        # (its object file holds nothing another file or the start of the program could come to use)
        if(MSVC)
            add_test(NAME ai_wide_names COMMAND ${CMAKE_COMMAND} "-DOBJECT=$<TARGET_OBJECTS:juraic_wide_boards>" "-DLINKER=${CMAKE_LINKER}"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/wide_names.cmake" CONFIGURATIONS Release)
        else()
            add_test(NAME ai_wide_names COMMAND ${CMAKE_COMMAND} "-DOBJECT=$<TARGET_OBJECTS:juraic_wide_boards>" "-DNM=${CMAKE_NM}"
                "-DOBJDUMP=${CMAKE_OBJDUMP}" -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/wide_names.cmake")
        endif()
        if(MSVC)
            add_test(NAME ai_avx2_names COMMAND ${CMAKE_COMMAND}
                "-DOBJECT=$<TARGET_OBJECTS:juraic_avx2_boards>"
                "-DLINKER=${CMAKE_LINKER}"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/wide_names.cmake" CONFIGURATIONS Release)
        else()
            add_test(NAME ai_avx2_names COMMAND ${CMAKE_COMMAND}
                "-DOBJECT=$<TARGET_OBJECTS:juraic_avx2_boards>"
                "-DNM=${CMAKE_NM}"
                "-DOBJDUMP=${CMAKE_OBJDUMP}" -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/wide_names.cmake")
        endif()
    endif()
    # The ways over soonest among the buttons of every frame (ai/fastest.h).
    add_executable(airborne_route_tests tests/airborne_route_tests.cpp)
    add_test(NAME ai_airborne_routes COMMAND airborne_route_tests)
    add_executable(picture_delay_tests tests/picture_delay_tests.cpp)
    target_link_libraries(picture_delay_tests PRIVATE Threads::Threads)
    add_test(NAME realgame_picture_delay COMMAND picture_delay_tests)

    add_executable(pad_history_tests tests/pad_history_tests.cpp)
    target_include_directories(pad_history_tests PRIVATE tests/pad_stub)
    add_test(NAME pad_history COMMAND pad_history_tests)
    add_executable(picture_routes_tests tests/picture_routes_tests.cpp)
    target_link_libraries(picture_routes_tests PRIVATE Threads::Threads)
    add_test(NAME picture_routes COMMAND picture_routes_tests)
    add_executable(fastest_tests tests/fastest_tests.cpp ai/fastest.h ai/input.h)
    add_test(NAME ai_fastest_ways COMMAND fastest_tests)
    # The tables of the ways from the spawn, looked up instead of searched (ai/route_table.h).
    add_executable(route_table_tests tests/route_table_tests.cpp tools/route_table_whole.h ai/route_table.h ai/route_tables.h)
    target_link_libraries(route_table_tests PRIVATE Threads::Threads)
    # (a thread of the tests takes the stack a search takes: more than the megabyte a thread has on Windows)
    if(MSVC)
        target_link_options(route_table_tests PRIVATE /STACK:8388608)
    endif()
    # (route-tables/routes.bin is a file of this source: placements drawn at random are searched again)
    add_test(NAME ai_route_tables COMMAND route_table_tests "${CMAKE_CURRENT_SOURCE_DIR}/route-tables/routes.bin")
    # The reading of the real game's screen (play/realgame_read.h, realgame_follow.h), with pictures drawn from rounds of this program.
    add_executable(realgame_tests tests/realgame_tests.cpp play/realgame_read.h play/realgame_follow.h play/realgame_drive.h play/realgame_film.h play/realgame_log.h play/realgame_menu.h play/realgame_pace.h ai/observe.h ai/agents.h)
    target_link_libraries(realgame_tests PRIVATE Threads::Threads)
    add_test(NAME realgame_screen_read COMMAND realgame_tests "${CMAKE_CURRENT_BINARY_DIR}")
    # (13 minutes on Windows run alone, longer on slower machines: more than the default 25)
    set_tests_properties(realgame_screen_read PROPERTIES TIMEOUT 3600)
    foreach(screen_test IN ITEMS screen_reveal screen_time screen_transport)
        add_executable(${screen_test}_tests tests/${screen_test}_tests.cpp)
        target_link_libraries(${screen_test}_tests PRIVATE Threads::Threads)
        if(MSVC)
            target_link_options(${screen_test}_tests PRIVATE /STACK:8388608)
        endif()
    endforeach()
    add_test(NAME realgame_screen_reveal COMMAND screen_reveal_tests)
    add_test(NAME realgame_screen_time COMMAND screen_time_tests)
    add_test(NAME realgame_screen_prepare COMMAND screen_transport_tests --prepare)
    add_executable(realgame_replay tools/realgame_replay.cpp tools/realgame_replay_drive.h)
    target_link_libraries(realgame_replay PRIVATE Threads::Threads)
    add_executable(realgame_fall_check tools/realgame_fall_check.cpp tools/realgame_fall_check.h)
    target_link_libraries(realgame_fall_check PRIVATE Threads::Threads)
    add_executable(realgame_tools_tests tests/realgame_tools_tests.cpp)
    add_test(NAME realgame_tools COMMAND realgame_tools_tests)
    # The pairs put unseen under a light, numbered as the next pair appears.
    add_test(NAME realgame_put_unseen COMMAND realgame_tests --put-unseen)
    # The frames of presses a pair seen last is counted from each placement: as the game's controller has them.
    add_test(NAME realgame_presses COMMAND realgame_tests --presses)
    # Parts of the mode of the real game that are plain C++ (no window, no pad).
    add_executable(realgame_parts_tests tests/realgame_parts_tests.cpp tests/character_screen.h play/realgame_character.h)
    target_link_libraries(realgame_parts_tests PRIVATE Threads::Threads)
    add_test(NAME realgame_parts COMMAND realgame_parts_tests)
    # Playing the real game through its memory (play/memory/primary_play14.h), on rounds of this program's engine shown as
    # that memory is read (play/memory/primary_madeup14.h).
    add_executable(realgame_memory_primary_play_tests tests/realgame_memory_primary_play_tests.cpp play/memory/primary_play14.h play/memory/primary_madeup14.h play/memory/primary14.h ai/agents.h)
    target_link_libraries(realgame_memory_primary_play_tests PRIVATE Threads::Threads)
    add_test(NAME realgame_memory_primary_play COMMAND realgame_memory_primary_play_tests)
    set_tests_properties(realgame_memory_primary_play PROPERTIES TIMEOUT 3600)
    add_test(NAME ai_match_same_result COMMAND ai_match --self-test)
    add_test(NAME ai_toko_same_result COMMAND ai_toko --self-test)
    add_test(NAME ai_toko_replay_lines COMMAND ai_toko --replay-self-test)
    add_test(NAME ai_tune_same_result COMMAND ai_tune --self-test)
    foreach(tool match toko tune)
        juraic_test_plain_boards(ai_${tool}_same_result ai_${tool} --self-test)
    endforeach()
    # Replays saved by the game on Windows (tests/fixtures/replays), played by the game of this system without a window:
    # every round must end as it ended there (<name>.expected, which must be there). They are copied first:
    # --check-replay-expected writes <name>.result next to the replay.
    if(TARGET juraic_field_game)
        # (made anew at every configure, a file at a time: a file removed from the source is not left among the copies,
        #  a file changed or added or removed there configures again)
        file(REMOVE_RECURSE "${CMAKE_CURRENT_BINARY_DIR}/replay-fixtures")
        file(GLOB replay_fixture_files CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/replays/*")
        foreach(fixture ${replay_fixture_files})
            get_filename_component(name "${fixture}" NAME)
            configure_file("${fixture}" "${CMAKE_CURRENT_BINARY_DIR}/replay-fixtures/${name}" COPYONLY)
        endforeach()
        file(GLOB replay_fixtures CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/replays/*.jfreplay")
        foreach(replay ${replay_fixtures})
            get_filename_component(name "${replay}" NAME)
            get_filename_component(stem "${replay}" NAME_WE)
            add_test(NAME replay_as_on_windows_${stem} COMMAND juraic_field_game --check-replay-expected "${CMAKE_CURRENT_BINARY_DIR}/replay-fixtures/${name}")
        endforeach()
    endif()

    find_package(Python3 COMPONENTS Interpreter QUIET)
    if(WIN32)
        foreach(name gui_model_tests editor_tests console_tests)
            add_executable(${name} tests/${name}.cpp)
            target_link_libraries(${name} PRIVATE juraic_engine)
            if(MINGW)
                target_link_options(${name} PRIVATE -municode)
            endif()
        endforeach()
        # (the results of the generator shipped in examples/: one of 6 x 13 and one of 10 x 18)
        target_compile_definitions(editor_tests PRIVATE JURAIC_EXAMPLES_DIR="${CMAKE_CURRENT_SOURCE_DIR}/examples")
        add_test(NAME gui_model_and_archives COMMAND gui_model_tests "${CMAKE_CURRENT_BINARY_DIR}/gui-model-test")
        add_test(NAME editor_model_and_specials COMMAND editor_tests "${CMAKE_CURRENT_BINARY_DIR}/editor-test")
        add_test(NAME gui_native_integration COMMAND juraic_generator_gui --self-test "${CMAKE_CURRENT_BINARY_DIR}/gui-native-test")
        set_tests_properties(gui_native_integration PROPERTIES TIMEOUT 240)
        if(MSVC AND SDL3_FOUND)
            # The controllers of the game: which pads SDL reads (play/pad.h).
            add_executable(pad_tests tests/pad_tests.cpp play/pad.h)
            target_compile_definitions(pad_tests PRIVATE JURAIC_PADS_SDL)
            target_link_libraries(pad_tests PRIVATE SDL3::SDL3 windowsapp xinput)
            add_test(NAME game_pads COMMAND pad_tests)
        endif()
        if(MSVC)
            # The window the mode of the real game reads, with and without the memory read (play/memory/window_watch14.h).
            add_executable(realgame_window_tests tests/realgame_window_tests.cpp play/memory/window_watch14.h)
            add_test(NAME realgame_window COMMAND realgame_window_tests)
            add_executable(realgame_memory_tests tests/realgame_memory_tests.cpp)
            if(JURAIC_REALGAME_MEMORY)
                target_compile_definitions(realgame_memory_tests PRIVATE JURAIC_REALGAME_MEMORY=1)
                target_compile_definitions(realgame_tests PRIVATE JURAIC_REALGAME_MEMORY=1)
                # Offline record diagnostics, built explicitly for verification.
                add_executable(realgame_primary_decide EXCLUDE_FROM_ALL tools/realgame_primary_decide.cpp)
                add_executable(realgame_primary_play EXCLUDE_FROM_ALL tools/realgame_primary_play_win.cpp)
                foreach(tool realgame_primary_decide realgame_primary_play)
                    target_include_directories(${tool} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
                    target_compile_definitions(${tool} PRIVATE JURAIC_REALGAME_MEMORY=1)
                    target_link_libraries(${tool} PRIVATE Threads::Threads)
                endforeach()
                add_executable(realgame_predictive_input_tests tests/realgame_predictive_input_tests.cpp)
                add_test(NAME realgame_predictive_input COMMAND realgame_predictive_input_tests)
                add_executable(realgame_keys_tests tests/realgame_keys_tests.cpp play/realgame_keys_win.h)
                target_include_directories(realgame_keys_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
                target_link_libraries(realgame_keys_tests PRIVATE user32)
                add_test(NAME realgame_keys COMMAND realgame_keys_tests)
                add_executable(realgame_key_release_tests tests/realgame_key_release_tests.cpp play/realgame_keys_win.h)
                target_include_directories(realgame_key_release_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
                target_link_libraries(realgame_key_release_tests PRIVATE user32)
                add_test(NAME realgame_key_release COMMAND realgame_key_release_tests)
                add_executable(realgame_memory_round_tests tests/realgame_tests.cpp)
                target_compile_definitions(realgame_memory_round_tests PRIVATE JURAIC_REALGAME_MEMORY=1 JURAIC_MEMORY_ROUNDS_ONLY=1)
                target_link_libraries(realgame_memory_round_tests PRIVATE Threads::Threads)
                add_test(NAME realgame_memory_simulated_pad COMMAND realgame_memory_round_tests)
                set_tests_properties(realgame_memory_simulated_pad PROPERTIES TIMEOUT 300)
                foreach(part follow lifecycle data driver pagequery owner owned_pose owned_pose_gate motion published_next primary runtime)
                    add_executable(realgame_memory_${part}_tests tests/realgame_memory_${part}_tests.cpp)
                    target_compile_definitions(realgame_memory_${part}_tests PRIVATE JURAIC_REALGAME_MEMORY=1)
                    target_link_libraries(realgame_memory_${part}_tests PRIVATE Threads::Threads)
                    add_test(NAME realgame_memory_${part} COMMAND realgame_memory_${part}_tests)
                endforeach()
            endif()
            add_test(NAME realgame_picture_levels COMMAND juraic_field_game --check-picture-levels "${CMAKE_CURRENT_BINARY_DIR}/picture-levels.txt")
            add_test(NAME realgame_memory_rights COMMAND realgame_memory_tests $<TARGET_FILE:juraic_field_game>)
            # The virtual pad of the mode of the real game (play/realgame_win.h): plugged in only with
            # JURAIC_TEST_VIRTUAL_PAD=1 set, skipped otherwise.
            add_executable(realgame_pad_tests tests/realgame_pad_tests.cpp play/realgame_win.h play/realgame_pad_win.h)
            target_link_libraries(realgame_pad_tests PRIVATE vigem_client windowsapp d3d11 dxgi dwmapi user32 winmm)
            if(JURAIC_REALGAME_DEBUG)
                target_compile_definitions(realgame_pad_tests PRIVATE JURAIC_REALGAME_DEBUG=1)
            endif()
            add_test(NAME realgame_virtual_pad COMMAND realgame_pad_tests)
            set_tests_properties(realgame_virtual_pad PROPERTIES SKIP_RETURN_CODE 77)
            # The same pad with the client of ViGEmBus replaced in the test (no driver, nothing plugged in).
            add_executable(realgame_pad_send_tests tests/realgame_pad_send_tests.cpp play/realgame_pad_win.h)
            target_include_directories(realgame_pad_send_tests PRIVATE third_party/ViGEmClient/include)
            add_test(NAME realgame_pad_send COMMAND realgame_pad_send_tests)
            # The character of the AI's seat picked by the mode, with the same client replaced and no window shown.
            add_executable(realgame_character_tests tests/realgame_character_tests.cpp tests/character_screen.h play/realgame_win.h play/realgame_character.h)
            target_include_directories(realgame_character_tests PRIVATE third_party/ViGEmClient/include)
            target_link_libraries(realgame_character_tests PRIVATE windowsapp d3d11 dxgi dwmapi user32 winmm)
            if(JURAIC_REALGAME_MEMORY)
                target_compile_definitions(realgame_character_tests PRIVATE JURAIC_REALGAME_MEMORY=1 JURAIC_NET_SEAT=1)
            endif()
            add_test(NAME realgame_character COMMAND realgame_character_tests)
            # The client of ViGEmBus itself, with or without the driver: what it keeps of a client disconnected and freed.
            add_executable(vigem_client_tests tests/vigem_client_tests.cpp)
            target_include_directories(vigem_client_tests PRIVATE third_party/ViGEmClient/include third_party/ViGEmClient/src)
            target_link_libraries(vigem_client_tests PRIVATE setupapi)
            add_test(NAME realgame_vigem_client COMMAND vigem_client_tests)
        endif()
    endif()
    if(Python3_Interpreter_FOUND)
    add_test(NAME game_language COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_language.py")
        if(WIN32)
            add_test(NAME editor_independent_simulation
                COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_editor.py" "${CMAKE_CURRENT_BINARY_DIR}/editor-test")
            set_tests_properties(editor_independent_simulation PROPERTIES DEPENDS editor_model_and_specials)
            add_test(NAME gui_independent_replay
                COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_gui_artifacts.py"
                    "${CMAKE_CURRENT_BINARY_DIR}/gui-native-test" "${CMAKE_CURRENT_BINARY_DIR}/gui-model-test")
            set_tests_properties(gui_independent_replay PROPERTIES DEPENDS "gui_native_integration;gui_model_and_archives")
            add_test(NAME windows_console_utf8
                COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_console.py"
                    "$<TARGET_FILE:console_tests>" "$<TARGET_FILE:random_19_chain>")
        endif()
        add_test(NAME game_independent_simulation
            COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_game.py" "${CMAKE_CURRENT_BINARY_DIR}/game-test.log")
        set_tests_properties(game_independent_simulation PROPERTIES DEPENDS game_rules)
        add_test(NAME independent_output_verification
            COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/verify_output.py"
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/solutions.log" --allow-extra)
        add_test(NAME config_and_generation_integration
            COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_cli.py"
                "$<TARGET_FILE:random_19_chain>")
        # Every chain length, colour count and extra range, verified independently.
        add_test(NAME all_chain_lengths
            COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_all_chains.py"
                "$<TARGET_FILE:random_19_chain>" "${CMAKE_CURRENT_SOURCE_DIR}/config.ini")
        set_tests_properties(all_chain_lengths PROPERTIES TIMEOUT 300)
        # The same for the 10 x 18 field: chain lengths 1 to 47.
        add_test(NAME all_chain_lengths_10x18
            COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_all_wide.py"
                "$<TARGET_FILE:random_19_chain>" "${CMAKE_CURRENT_SOURCE_DIR}/config.ini")
        set_tests_properties(all_chain_lengths_10x18 PROPERTIES TIMEOUT 1500)
    endif()
endif()

add_custom_target(generator_runtime_files ALL
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${CMAKE_CURRENT_SOURCE_DIR}/config.ini"
        "$<TARGET_FILE_DIR:random_19_chain>/config.ini"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${CMAKE_CURRENT_SOURCE_DIR}/run.cmd"
        "$<TARGET_FILE_DIR:random_19_chain>/run.cmd"
    DEPENDS random_19_chain
)

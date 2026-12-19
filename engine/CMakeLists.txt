cmake_minimum_required(VERSION 3.20)
project(TheSimsVita CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Platform-independent engine code, shared by the PC and Vita builds.
add_library(ts_engine STATIC
    src/files/far.cpp
    src/files/iff.cpp
    src/files/chunks.cpp
    src/files/install.cpp
    src/core/png.cpp
    src/core/jpeg.cpp
    src/core/work_pool.cpp
    src/core/thread_clock.cpp
    src/core/memory_kind.cpp
    src/core/log_sink.cpp src/core/log_keep.cpp
    src/core/bmp.cpp
    src/files/objects.cpp
    src/files/lot_chunks.cpp
    src/files/objm.cpp
    src/files/iff_write.cpp
    src/files/content.cpp
    src/files/character.cpp
    src/world/lot.cpp
    src/world/rooms.cpp
    src/world/object_code.cpp
    src/world/roofs.cpp
    src/render/canvas.cpp
    src/render/lot_painter.cpp
    src/render/wall_painter.cpp
    src/render/draw_list.cpp
    src/render/sprite_cache.cpp
    src/render/grass.cpp
    src/ui/text.cpp
    src/ui/buttons.cpp
    src/ui/ui_art.cpp
    src/ui/lang.cpp
    src/world/interactions.cpp
    src/world/characters.cpp
    src/render/sim_painter.cpp
    src/world/neighborhood.cpp
    src/world/create_sim.cpp
    src/world/hood_import.cpp src/world/share.cpp src/world/fam_file.cpp src/vm/fam_export.cpp
    src/audio/sound.cpp
    src/audio/hit.cpp
    src/audio/mp3.cpp
    src/vm/vm.cpp
    src/vm/memory.cpp
    src/vm/queue.cpp
    src/vm/avatar.cpp
    src/vm/routing.cpp
    src/vm/rect_router.cpp
    src/vm/save.cpp
    src/vm/primitives_core.cpp
    src/vm/primitives_world.cpp
    src/vm/buy.cpp
    src/vm/people.cpp
    src/vm/build.cpp
)
target_include_directories(ts_engine PUBLIC src)
target_include_directories(ts_engine PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../third_party/minimp3)   # minimp3 (CC0): MP3 music
target_include_directories(ts_engine PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../third_party/stb)   # stb_image (public domain): the intro's JPEGs
if(MSVC)
    target_compile_options(ts_engine PUBLIC /W4 /utf-8)
    target_compile_definitions(ts_engine PUBLIC _CRT_SECURE_NO_WARNINGS)
else()
    target_compile_options(ts_engine PUBLIC -Wall -Wextra)
endif()

# 32-bit PowerPC (the Wii U) has no 64-bit atomic instructions: GCC calls libatomic for them.
if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(ppc|powerpc)$" AND NOT WIIU)
    target_link_libraries(ts_engine PUBLIC atomic)
endif()

if(WIIU)
    # The Wii U (devkitPPC + wut: cmake -DCMAKE_TOOLCHAIN_FILE=$DEVKITPRO/cmake/WiiU.cmake).
    # Stage 1 of the port: the engine library alone. The viewer needs a GX2 renderer in place
    # of OpenGL (src/gfx) and the GamePad's input; see docs/WIIU_PORT.md.
    target_compile_definitions(ts_engine PUBLIC TS_WIIU=1 PRIVATE STBI_NO_THREAD_LOCALS)   # (no thread-local storage in an RPX: core/tls.h)
    target_sources(ts_engine PRIVATE src/core/atomic64_wiiu.cpp)   # (no libatomic in devkitPPC)

    # The game: the viewer on SDL2 (input, sound) with the renderer on GX2 (src/gfx/gx2gl.cpp).
    find_package(SDL2 REQUIRED)
    file(GLOB TS_VIEWER_SOURCES ${CMAKE_CURRENT_SOURCE_DIR}/apps/viewer/*.cpp ${CMAKE_CURRENT_SOURCE_DIR}/apps/viewer/*.h)
    set(TS_BUILD_NUMBER_CPP ${CMAKE_CURRENT_BINARY_DIR}/build_number.cpp)
    set(TS_BUILD_COUNTER ${CMAKE_CURRENT_SOURCE_DIR}/../private/build_number.txt)
    add_custom_command(OUTPUT ${TS_BUILD_NUMBER_CPP}
        COMMAND ${CMAKE_COMMAND} -DCOUNTER=${TS_BUILD_COUNTER} -DOUT=${TS_BUILD_NUMBER_CPP} -DBUMP=0
                -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/build_number.cmake
        DEPENDS ${TS_VIEWER_SOURCES} ${CMAKE_CURRENT_SOURCE_DIR}/cmake/build_number.cmake
        VERBATIM)
    add_library(ts_gfx STATIC src/gfx/gl.cpp src/gfx/gx2gl.cpp src/gfx/sprite_renderer.cpp src/gfx/lot_layer.cpp)
    # CafeGLSL (github.com/Exzap/CafeGLSL), the GLSL compiler for GX2, as a static portlib:
    # build it with its cafecompiler/compile_for_cafe.sh and put it in portlibs/wiiu.
    find_package(cafeglsl CONFIG QUIET)
    if(TARGET cafeglsl::cafeglsl)
        target_link_libraries(ts_gfx PUBLIC cafeglsl::cafeglsl)
    else()
        find_library(TS_CAFEGLSL cafeglsl REQUIRED)
        target_link_libraries(ts_gfx PUBLIC ${TS_CAFEGLSL} -Wl,--gc-sections)
    endif()
    target_link_libraries(ts_gfx PUBLIC ts_engine SDL2::SDL2)
    add_executable(thesims apps/viewer/main.cpp apps/viewer/lot_ui.cpp apps/viewer/buy_ui.cpp apps/viewer/controls_guide.cpp
        apps/viewer/family_ui.cpp apps/viewer/head_art.cpp apps/viewer/memory_probe.cpp apps/viewer/big_blocks.cpp
        apps/viewer/audio.cpp apps/viewer/ambience.cpp apps/viewer/adhoc_link.cpp apps/viewer/wiiu_platform.cpp
        ${TS_BUILD_NUMBER_CPP})
    target_link_libraries(thesims PRIVATE ts_gfx SDL2::SDL2main)
    # The Wii Remote's pointer as the mouse (apps/viewer/wiiu_platform.cpp): SDL's reads of the remotes pass there first.
    target_link_options(thesims PRIVATE -Wl,--wrap=KPADReadEx -Wl,--wrap=SDL_GetMouseState -Wl,--wrap=SDL_GameControllerOpen)
    wut_create_rpx(thesims)
    # The home menu's icon and splash screens come from the player's own game (EA's art, never in this
    # repository): make them with tools/make_wiiu_art.py and pass the folder as TS_WIIU_ART.
    set(TS_WIIU_ART "" CACHE PATH "tools/make_wiiu_art.py's folder: the WUHB's icon and splash screens")
    set(TS_WIIU_ART_ARGS)
    if(TS_WIIU_ART AND EXISTS "${TS_WIIU_ART}/icon.png")
        list(APPEND TS_WIIU_ART_ARGS ICON "${TS_WIIU_ART}/icon.png"
             TVSPLASH "${TS_WIIU_ART}/tv_splash.png" DRCSPLASH "${TS_WIIU_ART}/drc_splash.png")
    endif()
    wut_create_wuhb(thesims
        NAME "The Sims"
        SHORTNAME "The Sims"
        AUTHOR "The Sims Vita port"
        CONTENT ${CMAKE_CURRENT_SOURCE_DIR}/../assets/ui_remaster
        ${TS_WIIU_ART_ARGS})
elseif(NOT VITA)
    add_executable(scan_install tools/scan_install.cpp)
    target_link_libraries(scan_install PRIVATE ts_engine)
    add_executable(dump_sprites tools/dump_sprites.cpp)
    target_link_libraries(dump_sprites PRIVATE ts_engine)
    add_executable(list_objects tools/list_objects.cpp)
    target_link_libraries(list_objects PRIVATE ts_engine)
    add_executable(lot_info tools/lot_info.cpp)
    target_link_libraries(lot_info PRIVATE ts_engine)
    add_executable(scan_characters tools/scan_characters.cpp)
    target_link_libraries(scan_characters PRIVATE ts_engine)
    add_executable(fam_roundtrip tools/fam_roundtrip.cpp)
    target_link_libraries(fam_roundtrip PRIVATE ts_engine)
    add_executable(fam_splice tools/fam_splice.cpp)
    target_link_libraries(fam_splice PRIVATE ts_engine)
    add_executable(dump_bhav tools/dump_bhav.cpp)
    target_link_libraries(dump_bhav PRIVATE ts_engine)
    add_executable(run_vm tools/run_vm.cpp)
    target_link_libraries(run_vm PRIVATE ts_engine)
    add_executable(cas_time tools/cas_time.cpp)
    target_link_libraries(cas_time PRIVATE ts_engine)
    add_executable(hit_sweep tools/hit_sweep.cpp)
    target_link_libraries(hit_sweep PRIVATE ts_engine)
    add_executable(sweep tools/sweep.cpp)
    target_link_libraries(sweep PRIVATE ts_engine)
    add_executable(item_test tools/item_test.cpp)
    target_link_libraries(item_test PRIVATE ts_engine)
    add_executable(log_test tools/log_test.cpp)   # the log's writer under load, counted (core/log_sink.h)
    target_link_libraries(log_test PRIVATE ts_engine)
    add_executable(suit_test tools/suit_test.cpp)   # every suit asked for by name: the table against the search (world/characters.cpp)
    target_link_libraries(suit_test PRIVATE ts_engine)
    add_executable(endian_test tools/endian_test.cpp)   # the file formats on a big-endian host (Wii U) as on the PC
    target_link_libraries(endian_test PRIVATE ts_engine)
    add_executable(render_lot tools/render_lot.cpp)
    target_link_libraries(render_lot PRIVATE ts_engine)

    # The build number (cmake/build_number.cmake): the PC shows the Vita's last, not bumped.
    file(GLOB TS_VIEWER_SOURCES ${CMAKE_CURRENT_SOURCE_DIR}/apps/viewer/*.cpp ${CMAKE_CURRENT_SOURCE_DIR}/apps/viewer/*.h)
    set(TS_BUILD_NUMBER_CPP ${CMAKE_CURRENT_BINARY_DIR}/build_number.cpp)
    set(TS_BUILD_COUNTER ${CMAKE_CURRENT_SOURCE_DIR}/../private/build_number.txt)
    add_custom_command(OUTPUT ${TS_BUILD_NUMBER_CPP}
        COMMAND ${CMAKE_COMMAND} -DCOUNTER=${TS_BUILD_COUNTER} -DOUT=${TS_BUILD_NUMBER_CPP} -DBUMP=0
                -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/build_number.cmake
        DEPENDS ${TS_VIEWER_SOURCES} ${CMAKE_CURRENT_SOURCE_DIR}/cmake/build_number.cmake
        VERBATIM)

    # The lot viewer: SDL2 + OpenGL, the same renderer the Vita build uses.
    if(WIN32)
        find_package(SDL2 CONFIG PATHS ${CMAKE_CURRENT_SOURCE_DIR}/../third_party/SDL2-2.30.10/cmake NO_DEFAULT_PATH)
        set(TS_GL_LIBRARY opengl32)
    else()
        # Linux: the system's SDL2 and OpenGL (the same SDL2 code path the Wii U build takes).
        find_package(SDL2 CONFIG)
        find_package(OpenGL)
        set(TS_GL_LIBRARY OpenGL::GL)
        if(TARGET SDL2::SDL2 AND NOT TARGET SDL2::SDL2main)
            add_library(SDL2::SDL2main INTERFACE IMPORTED)
        endif()
    endif()
    if(SDL2_FOUND)
        add_library(ts_gfx STATIC src/gfx/gl.cpp src/gfx/sprite_renderer.cpp src/gfx/lot_layer.cpp)
        target_link_libraries(ts_gfx PUBLIC ts_engine SDL2::SDL2 ${TS_GL_LIBRARY})
        add_executable(viewer apps/viewer/main.cpp apps/viewer/lot_ui.cpp apps/viewer/buy_ui.cpp apps/viewer/controls_guide.cpp apps/viewer/family_ui.cpp apps/viewer/head_art.cpp apps/viewer/memory_probe.cpp apps/viewer/big_blocks.cpp apps/viewer/audio.cpp apps/viewer/ambience.cpp apps/viewer/adhoc_link.cpp ${TS_BUILD_NUMBER_CPP})
        target_link_libraries(viewer PRIVATE ts_gfx SDL2::SDL2main)
        if(MSVC)   # (main.cpp passed the object format's 65,279 sections, 2026-11-11)
            target_compile_options(viewer PRIVATE /bigobj)
        endif()
        add_custom_command(TARGET viewer POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_FILE:SDL2::SDL2> $<TARGET_FILE_DIR:viewer>
            # The remastered buttons and the font beside the program (ui/), where it looks for them.
            COMMAND ${CMAKE_COMMAND} -E copy_directory ${CMAKE_CURRENT_SOURCE_DIR}/../assets/ui_remaster $<TARGET_FILE_DIR:viewer>/ui
            COMMAND ${CMAKE_COMMAND} -E copy_directory ${CMAKE_CURRENT_SOURCE_DIR}/../assets/fonts $<TARGET_FILE_DIR:viewer>/ui)
    else()
        message(STATUS "SDL2 not found in third_party: skipping the viewer")
    endif()
else()
    # The Vita build: the same viewer as a VPK, on SDL2 with the vitaGL backend.
    include("$ENV{VITASDK}/share/vita.cmake" REQUIRED)
    find_package(SDL2 REQUIRED)
    # The build number (cmake/build_number.cmake): up by one each time the viewer or the engine changed.
    file(GLOB TS_VIEWER_SOURCES ${CMAKE_CURRENT_SOURCE_DIR}/apps/viewer/*.cpp ${CMAKE_CURRENT_SOURCE_DIR}/apps/viewer/*.h)
    set(TS_BUILD_NUMBER_CPP ${CMAKE_CURRENT_BINARY_DIR}/build_number.cpp)
    add_custom_command(OUTPUT ${TS_BUILD_NUMBER_CPP}
        COMMAND ${CMAKE_COMMAND} -DCOUNTER=${CMAKE_CURRENT_SOURCE_DIR}/../private/build_number.txt -DOUT=${TS_BUILD_NUMBER_CPP} -DBUMP=1
                -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/build_number.cmake
        DEPENDS ${TS_VIEWER_SOURCES} ts_engine ${CMAKE_CURRENT_SOURCE_DIR}/cmake/build_number.cmake
        VERBATIM)
    add_executable(viewer apps/viewer/main.cpp apps/viewer/lot_ui.cpp apps/viewer/buy_ui.cpp apps/viewer/controls_guide.cpp apps/viewer/family_ui.cpp apps/viewer/head_art.cpp apps/viewer/memory_probe.cpp apps/viewer/big_blocks.cpp apps/viewer/audio.cpp apps/viewer/ambience.cpp apps/viewer/remote.cpp apps/viewer/adhoc_test.cpp apps/viewer/adhoc_link.cpp src/gfx/gl.cpp src/gfx/sprite_renderer.cpp src/gfx/lot_layer.cpp ${TS_BUILD_NUMBER_CPP})
    # vitaShaRK (vitaGL's runtime shader compiler) also needs these, which SDL2's package leaves out.
    target_link_libraries(viewer PRIVATE ts_engine SDL2::SDL2main SDL2::SDL2 vitaGL vitashark SceShaccCgExt taihen_stub ScePower_stub
                          SceNet_stub SceSysmodule_stub SceAVConfig_stub SceRegistryMgr_stub
                          ScePspnetAdhoc_stub SceNetCtl_stub SceCommonDialog_stub SceAppUtil_stub)   # (the last four: adhoc_test.cpp)
    # pthread whole: libstdc++ only weakly refers to it, and without it every std::mutex
    # silently does nothing (the sound thread and the game then raced over the voice list
    # and crashed when buy mode's music started).
    target_link_libraries(viewer PRIVATE -Wl,--whole-archive pthread -Wl,--no-whole-archive)
    # Unused code left out: a smaller ELF, which loads quicker and takes less memory.
    target_compile_options(ts_engine PRIVATE -ffunction-sections -fdata-sections)
    target_compile_options(viewer PRIVATE -ffunction-sections -fdata-sections)
    target_link_options(viewer PRIVATE -Wl,--gc-sections)
    # vita-elf-create puts ~4.5 KB of module tables after the code segment's end, and the linker
    # starts the data segment at the next 64 KB boundary: when the code happened to end within
    # 4.5 KB of a boundary the tool corrupted its heap and died (0xC0000374), which looked like a
    # size limit (5.21, 5.28, 5.37 and 6.0 MB all "crashed it", 2026-10-26..29; it was the gap, a 7%
    # chance a build). The toolchain's linker script takes a headroom for exactly this: with 64 KB
    # the gap is never short (found 2026-10-29; the buildscripts' issue 186 for RetroArch).
    target_link_options(viewer PRIVATE -Wl,--defsym=__sce_headroom=0x10000)
    # Link-time optimisation: the whole program optimised as one (inlining across files, dead
    # code gone), for speed and a smaller ELF. TS_NO_LTO=1 in the environment at configure time
    # leaves it out.
    if(NOT DEFINED ENV{TS_NO_LTO})
        target_compile_options(ts_engine PRIVATE -flto=auto -fno-fat-lto-objects)
        target_compile_options(viewer PRIVATE -flto=auto -fno-fat-lto-objects)
        target_link_options(viewer PRIVATE -flto=auto -O3)
        # Not the game's own code: optimised as a whole, its ticks took half as long again on the
        # Vita (20 -> 30 ms a tick at Solana, 2026-10-29), while everything else got faster.
        file(GLOB VM_SOURCES ${CMAKE_CURRENT_SOURCE_DIR}/src/vm/*.cpp)
        set_source_files_properties(${VM_SOURCES} PROPERTIES COMPILE_OPTIONS -fno-lto)
    endif()
    # And compiled for size where speed doesn't matter (loading, saving, menus), for a smaller
    # program (begun when vita-elf-create's crashes looked like a size limit, above; kept because
    # the program's code is memory the game could use). The simulation, the drawing and the main
    # loop stay compiled for speed.
    set_source_files_properties(
        apps/viewer/family_ui.cpp apps/viewer/buy_ui.cpp apps/viewer/controls_guide.cpp apps/viewer/head_art.cpp apps/viewer/memory_probe.cpp
        src/vm/save.cpp src/vm/build.cpp src/vm/people.cpp src/world/neighborhood.cpp src/world/create_sim.cpp src/world/hood_import.cpp src/world/share.cpp src/world/fam_file.cpp src/vm/fam_export.cpp
        src/world/lot.cpp src/world/rooms.cpp src/world/interactions.cpp src/world/characters.cpp
        src/core/jpeg.cpp src/core/png.cpp src/core/bmp.cpp src/core/memory_kind.cpp
        src/files/chunks.cpp src/files/objm.cpp src/files/iff_write.cpp src/files/lot_chunks.cpp src/files/far.cpp src/files/iff.cpp
        src/files/objects.cpp src/ui/ui_art.cpp src/ui/buttons.cpp src/vm/buy.cpp src/world/roofs.cpp src/files/character.cpp
        apps/viewer/lot_ui.cpp src/files/content.cpp src/files/install.cpp apps/viewer/remote.cpp src/audio/hit.cpp src/audio/mp3.cpp src/audio/sound.cpp
        PROPERTIES COMPILE_OPTIONS -Os)
    vita_create_self(eboot.bin viewer)
    # The home screen's art: made from the user's own install by tools/make_livearea.py into
    # build/livearea (EA's art, so never in git); the bubble's name is just the game's.
    set(LIVEAREA ${CMAKE_CURRENT_SOURCE_DIR}/../build/livearea/sce_sys)
    set(LIVEAREA_FILES)
    if(EXISTS ${LIVEAREA}/icon0.png)
        list(APPEND LIVEAREA_FILES
            FILE ${LIVEAREA}/icon0.png sce_sys/icon0.png
            FILE ${LIVEAREA}/pic0.png sce_sys/pic0.png
            FILE ${LIVEAREA}/livearea/contents/bg.png sce_sys/livearea/contents/bg.png
            FILE ${LIVEAREA}/livearea/contents/startup.png sce_sys/livearea/contents/startup.png
            FILE ${LIVEAREA}/livearea/contents/template.xml sce_sys/livearea/contents/template.xml)
    else()
        message(STATUS "No build/livearea: run tools/make_livearea.py for the home screen art")
    endif()
    # The remastered mode buttons in the VPK (app0:ui), used when the card's ui folder has none.
    file(GLOB REMASTER_BMPS ${CMAKE_CURRENT_SOURCE_DIR}/../assets/ui_remaster/*.bmp)
    foreach(bmp ${REMASTER_BMPS})
        get_filename_component(bmp_name ${bmp} NAME)
        list(APPEND LIVEAREA_FILES FILE ${bmp} ui/${bmp_name})
    endforeach()
    # And the start-up and loading screen as app0:ui/splash.bmp, used when the card's ui folder has
    # none: the cover's eight Sims with the Legacy Collection logo (the user, 2026-11-10: the logo on
    # the loading screen, the LiveArea keeps its no-logo picture) at 960 x 544, in private/splash
    # (never in git).
    set(SPLASH_BMP ${CMAKE_CURRENT_SOURCE_DIR}/../private/splash/splash_people.bmp)
    if(EXISTS ${SPLASH_BMP})
        list(APPEND LIVEAREA_FILES FILE ${SPLASH_BMP} ui/splash.bmp)
    else()
        message(STATUS "No ${SPLASH_BMP}: the VPK starts on the game's own start-up picture")
    endif()
    # A public release (tools/make_release.ps1: -DTS_PUBLIC=ON -DTS_VERSION=1.2.1): its own title ID
    # and version, and the testing hooks (env.txt, the remote listener) compiled out.
    # The Vita's APP_VER has two numbers, XX.YY. A version major.minor[.patch] goes in as
    # major.(minor x 10 + patch) from 1.2.1 on (1.2.1 -> 01.21, 1.3 -> 01.30), so patches sort between minors;
    # minor and patch 0-9 then. The ones before kept their minor as it was (1.0 01.00, 1.1 01.01, 1.2 01.02).
    option(TS_PUBLIC "Public release build" OFF)
    set(TS_VERSION "dev" CACHE STRING "Release version, major.minor[.patch] (public builds)")
    set(TS_VPK_NAME "The Sims" CACHE STRING "The bubble's name")
    if(TS_PUBLIC)
        if(NOT TS_VERSION MATCHES "^([0-9]+)\\.([0-9]+)(\\.([0-9]+))?$")
            message(FATAL_ERROR "TS_VERSION must be major.minor or major.minor.patch (e.g. 1.2.1), not '${TS_VERSION}'")
        endif()
        set(VPK_VERSION_MAJOR ${CMAKE_MATCH_1})
        set(VPK_VERSION_MINOR ${CMAKE_MATCH_2})
        set(VPK_VERSION_PATCH "${CMAKE_MATCH_4}")   # (quoted: unquoted and empty, set() unset it and the default below never fired)
        if(VPK_VERSION_PATCH STREQUAL "")
            set(VPK_VERSION_PATCH 0)
        endif()
        if(VPK_VERSION_MAJOR GREATER 99 OR VPK_VERSION_MINOR GREATER 9 OR VPK_VERSION_PATCH GREATER 9)
            message(FATAL_ERROR "TS_VERSION: major 0-99, minor and patch 0-9")
        endif()
        math(EXPR VPK_VERSION_MINOR "${VPK_VERSION_MINOR} * 10 + ${VPK_VERSION_PATCH}")
        string(LENGTH "${VPK_VERSION_MAJOR}" major_len)
        string(LENGTH "${VPK_VERSION_MINOR}" minor_len)
        if(major_len EQUAL 1)
            set(VPK_VERSION_MAJOR "0${VPK_VERSION_MAJOR}")
        endif()
        if(minor_len EQUAL 1)
            set(VPK_VERSION_MINOR "0${VPK_VERSION_MINOR}")
        endif()
        set(VPK_VERSION "${VPK_VERSION_MAJOR}.${VPK_VERSION_MINOR}")
        set(TS_TITLE_ID "TSVITA001" CACHE STRING "Title ID")
        target_compile_definitions(viewer PRIVATE TS_PUBLIC=1)
    else()
        set(VPK_VERSION "01.00")
        set(TS_TITLE_ID "SIMS00001" CACHE STRING "Title ID")
    endif()
    target_compile_definitions(viewer PRIVATE TS_VERSION="${TS_VERSION}")
    target_compile_definitions(viewer PRIVATE TS_TITLE_ID="${TS_TITLE_ID}")
    # RetroFlow Launcher's cover for the game (250 x 320, the PS Vita band over the box art; EA's art, so in
    # private/splash, never in git): in the VPK as app0:ui/retroflow_cover.png, which the game puts in
    # RetroFlow's covers folder under its title ID at start-up (main.cpp).
    set(RETROFLOW_COVER ${CMAKE_CURRENT_SOURCE_DIR}/../private/splash/retroflow_cover.png)
    if(EXISTS ${RETROFLOW_COVER})
        list(APPEND LIVEAREA_FILES FILE ${RETROFLOW_COVER} ui/retroflow_cover.png)
    else()
        message(STATUS "No ${RETROFLOW_COVER}: RetroFlow shows the bubble's icon")
    endif()
    vita_create_vpk(TheSimsVita.vpk ${TS_TITLE_ID} eboot.bin VERSION ${VPK_VERSION} NAME "${TS_VPK_NAME}" ${LIVEAREA_FILES})
endif()

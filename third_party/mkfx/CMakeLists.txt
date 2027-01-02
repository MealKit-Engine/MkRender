# mkfx, the particle effect library, and MkFx, a MealKit suite tool on MkKit (SDL3 + SDL_Renderer + Dear ImGui).
#   build.bat                 (Windows: vcvars64 + Ninja, build\windows\bin\MkFx.exe, including tests)
#   cmake -S . -B build/linux -G Ninja -DCMAKE_BUILD_TYPE=Release && cmake --build build/linux && ctest --test-dir build/linux   (build/<os>: windows, linux, macos)
#   cmake --install build --prefix "%LOCALAPPDATA%\MealKit\tools\mkfx"   (the editor's [Tools] menu finds it there)
cmake_minimum_required(VERSION 3.25)
project(mkfx VERSION 0.20.3 LANGUAGES C CXX)

# Built on its own with clang or GCC: compiles through ccache and links with lld, where they are installed. A host project sets its own.
# Objects fit any folder this repository is checked out to (a git worktree, another machine), so paths are hashed relative to it and no
# precompiled headers are used (SDL's): those hold full paths
if(PROJECT_IS_TOP_LEVEL AND NOT MSVC AND NOT EMSCRIPTEN)
    find_program(MK_CCACHE_PROGRAM ccache)
    if(MK_CCACHE_PROGRAM AND (NOT CMAKE_CXX_COMPILER_LAUNCHER OR CMAKE_CXX_COMPILER_LAUNCHER MATCHES "(^|/)ccache$"))
        execute_process(COMMAND ${MK_CCACHE_PROGRAM} --version OUTPUT_VARIABLE mk_ccache_version ERROR_QUIET)
        if(mk_ccache_version MATCHES "version ([0-9]+\\.[0-9]+)" AND CMAKE_MATCH_1 VERSION_GREATER_EQUAL 4.8) # takes settings as arguments
            set(CMAKE_C_COMPILER_LAUNCHER ${MK_CCACHE_PROGRAM} "base_dir=${CMAKE_SOURCE_DIR}" "hash_dir=false")
            set(CMAKE_CXX_COMPILER_LAUNCHER ${CMAKE_C_COMPILER_LAUNCHER})
            set(CMAKE_DISABLE_PRECOMPILE_HEADERS ON)
        endif()
    endif()
    find_program(MK_LLD_PROGRAM ld.lld)
    if(MK_LLD_PROGRAM AND CMAKE_SYSTEM_NAME STREQUAL "Linux" AND CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
        add_link_options(-fuse-ld=lld)
    endif()
endif()

# The library: the .fx format and the particle update, without the engine and without a window. The engine vendors it (MealKit
# third_party/mkfx, tools/update_tool.ps1 mkfx) and gets only this; standalone the tool and the tests are built too.
option(MKFX_BUILD_TOOL "Build MkFx (SDL3 + Dear ImGui) and the tests" ${PROJECT_IS_TOP_LEVEL})
add_library(mkfx STATIC include/mkfx/Effect.h include/mkfx/Graph.h include/mkfx/Presets.h include/mkfx/Render.h include/mkfx/Sim.h src/Effect.cpp src/Graph.cpp src/Presets.cpp src/Sim.cpp)
target_include_directories(mkfx PUBLIC $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>)
target_compile_features(mkfx PUBLIC cxx_std_20)
if(MSVC)
    target_compile_options(mkfx PRIVATE /W4 /permissive- /utf-8 /Zc:__cplusplus /fp:precise)
    target_compile_definitions(mkfx PRIVATE _CRT_SECURE_NO_WARNINGS)
else()
    target_compile_options(mkfx PRIVATE -Wall -Wextra -ffp-contract=off) # the same particles on every compiler
endif()
if(NOT MKFX_BUILD_TOOL)
    return()
endif()

# Tool contract (MealKit-Contract, copied into third_party/mkcontract with that repo's tools/vendor.ps1)
set(MKCONTRACT_BUILD_TESTS OFF)
add_subdirectory(third_party/mkcontract)

# SDL3 (static, without tests/examples)
set(SDL_SHARED OFF CACHE BOOL "" FORCE)
set(SDL_STATIC ON CACHE BOOL "" FORCE)
set(SDL_TEST_LIBRARY OFF CACHE BOOL "" FORCE)
set(SDL_TESTS OFF CACHE BOOL "" FORCE)
set(SDL_EXAMPLES OFF CACHE BOOL "" FORCE)
set(SDL_INSTALL OFF CACHE BOOL "" FORCE)
add_subdirectory(third_party/SDL EXCLUDE_FROM_ALL)

set(imgui_dir ${CMAKE_CURRENT_SOURCE_DIR}/third_party/imgui)
add_library(mkfx_imgui STATIC
    ${imgui_dir}/imgui.cpp ${imgui_dir}/imgui_draw.cpp ${imgui_dir}/imgui_tables.cpp ${imgui_dir}/imgui_widgets.cpp
    ${imgui_dir}/backends/imgui_impl_sdl3.cpp ${imgui_dir}/backends/imgui_impl_sdlrenderer3.cpp)
target_include_directories(mkfx_imgui PUBLIC ${imgui_dir} ${imgui_dir}/backends)
target_link_libraries(mkfx_imgui PUBLIC SDL3::SDL3-static)
if(MSVC)
    target_compile_options(mkfx_imgui PRIVATE /utf-8)
endif()

# Tool kit (MkKit, copied into third_party/mkkit with that repo's tools/vendor.ps1): look, widgets, commands, window shell
set(MKKIT_IMGUI_TARGET mkfx_imgui)
set(MKKIT_DIR "${CMAKE_CURRENT_SOURCE_DIR}/third_party/mkkit" CACHE PATH "MkKit sources (a checkout while working on both)")
add_subdirectory(${MKKIT_DIR} ${CMAKE_CURRENT_BINARY_DIR}/mkkit)

# The game's renderer for the preview (MkRender, copied into third_party/mkrender; `MKFX_RENDERER OFF` or no DXC: the simple preview only) and
# the game's sound runtime (MkAudio, copied into third_party/mkaudio)
if(WIN32 OR CMAKE_SYSTEM_NAME STREQUAL "Linux")
    option(MKFX_RENDERER "Draw the preview with mkrender" ON)
else()
    option(MKFX_RENDERER "Draw the preview with mkrender" OFF) # macOS has no renderer without a Vulkan SDK
endif()
set(MKFX_MKRENDER_DIR "${CMAKE_CURRENT_SOURCE_DIR}/third_party/mkrender" CACHE PATH "MkRender sources (a checkout while working on both)")
if(MKFX_RENDERER)
    include(cmake/Dxc.cmake)
endif()
if(MKFX_RENDERER AND MKRENDER_DXC)
    if(NOT WIN32)
        set(MKRHI_BACKEND "Vulkan" CACHE STRING "mkrhi graphics backend (DX12, Vulkan or WebGPU)")
    endif()
    set(MKRHI_VULKAN_INCLUDE_DIRS ${CMAKE_CURRENT_SOURCE_DIR}/third_party/vulkan-headers/include ${CMAKE_CURRENT_SOURCE_DIR}/third_party/volk
        ${CMAKE_CURRENT_SOURCE_DIR}/third_party/vma)
    set(MKRHI_DX12_INCLUDE_DIRS ${CMAKE_CURRENT_SOURCE_DIR}/third_party/d3d12ma)
    set(MKBAKE_BC OFF)
    set(MKTERRAIN_STB_DIR ${CMAKE_CURRENT_SOURCE_DIR}/third_party/stb)
    set(MKRENDER_BUILD_TESTS OFF)
    set(MKRENDER_BUILD_TOOL OFF)
    add_subdirectory(${MKFX_MKRENDER_DIR} ${CMAKE_CURRENT_BINARY_DIR}/mkrender EXCLUDE_FROM_ALL)
endif()
set(MKAUDIO_MINIAUDIO_DIR ${CMAKE_CURRENT_SOURCE_DIR}/third_party/miniaudio)
set(MKAUDIO_STB_DIR ${CMAKE_CURRENT_SOURCE_DIR}/third_party/stb)
set(MKAUDIO_BUILD_TESTS OFF)
set(MKAUDIO_BUILD_TOOL OFF)
add_subdirectory(third_party/mkaudio EXCLUDE_FROM_ALL)

add_executable(MkFx WIN32 tool/main.cpp tool/Doc.h tool/ProjectFiles.h tool/ProjectFiles.cpp tool/App.h tool/App.cpp tool/Guides.cpp tool/Timeline.cpp tool/View.h tool/Values.h tool/Values.cpp tool/Inspector.cpp tool/GraphPanel.cpp tool/GraphStarts.h tool/GraphStarts.cpp tool/Preview.cpp tool/Import.cpp tool/Strings.h
    tool/Images.h tool/Images.cpp tool/Model.h tool/Model.cpp tool/Reaction.h tool/Reaction.cpp tool/Sound.h tool/Sound.cpp tool/GameView.h tool/GameView.cpp
    tool/Pictures.h tool/Pictures.cpp tool/Library.h tool/Library.cpp tool/Templates.h tool/Templates.cpp tool/Transform.h tool/Transform.cpp
    tool/Bake.h tool/Bake.cpp tool/Extras.cpp)
target_link_libraries(MkFx PRIVATE mkfx mkfx_imgui mkkit_sdl_app mkcontract mkcontract_client mkaudio SDL3::SDL3-static)
target_include_directories(MkFx SYSTEM PRIVATE third_party/stb third_party/cgltf)
if(TARGET mkrender)
    target_link_libraries(MkFx PRIVATE mkrender)
    # A project's particle shaders are compiled for the preview with this build's DXC and flags; the shaders they include are beside the program
    target_compile_definitions(MkFx PRIVATE MKFX_HAS_RENDERER=1 MKFX_DXC_PATH="${MKRENDER_DXC}" MKFX_DXC_VERSION="v1.9.2609"
        MKFX_SHADER_FLAGS="${MKRENDER_HOT_FLAGS}" MKFX_SHADER_DIR="${MKRENDER_SHADER_DIR}")
    add_custom_command(TARGET MkFx POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_directory ${MKFX_MKRENDER_DIR}/shaders $<TARGET_FILE_DIR:MkFx>/shaders) # in the packaged bin folder
    install(DIRECTORY ${MKFX_MKRENDER_DIR}/shaders DESTINATION .)
endif()
target_compile_definitions(MkFx PRIVATE MKFX_VERSION="${PROJECT_VERSION}")
# App icon on the window outside Windows, and beside the exe for the Linux .desktop entry (engine docs/TOOL_DESIGN.md section 5)
mkkit_embed_file(MkFx tool/res/MkFx.png kAppIconPng)
install(FILES ${CMAKE_CURRENT_SOURCE_DIR}/tool/res/MkFx.png DESTINATION .)
add_custom_command(TARGET MkFx POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_if_different ${CMAKE_CURRENT_SOURCE_DIR}/tool/res/MkFx.png $<TARGET_FILE_DIR:MkFx>) # in the packaged bin folder
if(WIN32)
    target_sources(MkFx PRIVATE tool/res/MkFx.rc) # app icon (engine docs/TOOL_DESIGN.md section 5)
    # rc.exe reports no dependencies: without this a regenerated icon never reaches the exe
    set_source_files_properties(tool/res/MkFx.rc PROPERTIES OBJECT_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/tool/res/MkFx.ico")
endif()
set_target_properties(MkFx PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)
foreach(config Debug Release RelWithDebInfo MinSizeRel)
    string(TOUPPER ${config} upper)
    set_target_properties(MkFx PROPERTIES RUNTIME_OUTPUT_DIRECTORY_${upper} ${CMAKE_BINARY_DIR}/bin)
endforeach()

# Manifest next to the program (MealKit tool contract). exe is written without an extension, .exe is appended on Windows
set(MKFX_VERSION ${PROJECT_VERSION})
configure_file(tool/mealkit-tool.txt ${CMAKE_BINARY_DIR}/bin/mealkit-tool.txt @ONLY)
if(WIN32)
    file(READ ${CMAKE_BINARY_DIR}/bin/mealkit-tool.txt manifest)
    string(REPLACE "exe MkFx\n" "exe MkFx.exe\n" manifest "${manifest}")
    file(WRITE ${CMAKE_BINARY_DIR}/bin/mealkit-tool.txt "${manifest}")
endif()
install(TARGETS MkFx RUNTIME DESTINATION .)
# Icon font (engine docs/TOOL_DESIGN.md section 2): read from beside the executable, so it is copied there and installed with it
add_custom_command(TARGET MkFx POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_if_different
    ${CMAKE_CURRENT_SOURCE_DIR}/third_party/fluent-icons/FluentSystemIcons-Regular.ttf $<TARGET_FILE_DIR:MkFx>)
install(FILES ${CMAKE_CURRENT_SOURCE_DIR}/third_party/fluent-icons/FluentSystemIcons-Regular.ttf DESTINATION .)
# UI font (Pretendard), read from beside the icon font
add_custom_command(TARGET MkFx POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_if_different
    ${CMAKE_CURRENT_SOURCE_DIR}/third_party/pretendard/Pretendard-Regular.ttf
    ${CMAKE_CURRENT_SOURCE_DIR}/third_party/pretendard/Pretendard-SemiBold.ttf $<TARGET_FILE_DIR:MkFx>)
install(FILES
    ${CMAKE_CURRENT_SOURCE_DIR}/third_party/pretendard/Pretendard-Regular.ttf
    ${CMAKE_CURRENT_SOURCE_DIR}/third_party/pretendard/Pretendard-SemiBold.ttf DESTINATION .)
install(FILES ${CMAKE_BINARY_DIR}/bin/mealkit-tool.txt DESTINATION .)
# Language files, read from beside the executable
mkkit_app_strings(MkFx strings)

# Every tr() text of the app has its line in every strings/<code>.txt (engine docs/TOOL_DESIGN.md section 4)
enable_testing()
add_executable(mkfx_strings_test tests/StringsTest.cpp tool/GraphStarts.cpp tool/Library.cpp tool/Templates.cpp tool/Images.cpp)
target_include_directories(mkfx_strings_test PRIVATE tool)
target_include_directories(mkfx_strings_test SYSTEM PRIVATE third_party/stb third_party/cgltf)
target_link_libraries(mkfx_strings_test PRIVATE mkkit_strings mkfx mkcontract)
target_compile_definitions(mkfx_strings_test PRIVATE TOOL_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tool" STRINGS_DIR="${CMAKE_CURRENT_SOURCE_DIR}/strings")
add_test(NAME mkfx_strings_test COMMAND mkfx_strings_test)
# .fx read/write against the engine's files, the particle update against the particles the engine recorded (tests/data/particles.golden), renaming
add_executable(mkfx_tests tests/EffectTests.cpp tool/ProjectFiles.cpp tool/Images.cpp tool/Model.cpp tool/Reaction.cpp
    tool/Library.cpp tool/Templates.cpp tool/Transform.cpp)
target_include_directories(mkfx_tests SYSTEM PRIVATE third_party/stb third_party/cgltf)
target_link_libraries(mkfx_tests PRIVATE mkfx mkcontract mkkit_strings)
target_include_directories(mkfx_tests PRIVATE tool) # Doc.h
target_compile_definitions(mkfx_tests PRIVATE MKFX_TEST_DATA="${CMAKE_CURRENT_SOURCE_DIR}/tests/data"
    MKFX_GOLDEN="${CMAKE_CURRENT_SOURCE_DIR}/tests/golden" MKFX_TEST_SCRATCH="${CMAKE_CURRENT_BINARY_DIR}/test_project")
add_test(NAME mkfx_tests COMMAND mkfx_tests)

# Node graphs: their text, every node, what they do to particles. --bench: what they cost
add_executable(mkfx_graph_tests tests/GraphTests.cpp tool/GraphStarts.cpp)
target_include_directories(mkfx_graph_tests PRIVATE tool)
target_link_libraries(mkfx_graph_tests PRIVATE mkfx)
target_compile_definitions(mkfx_graph_tests PRIVATE MKFX_GRAPH_SHADER="${MKFX_MKRENDER_DIR}/shaders/GpuGraph.hlsli")
add_test(NAME mkfx_graph_tests COMMAND mkfx_graph_tests)
# The same graphs on the graphics card against the processor. Without one (or a screen) it says SKIP and passes
if(TARGET mkrender)
    add_executable(mkfx_gpu_graph_test tests/GpuGraphTest.cpp)
    target_link_libraries(mkfx_gpu_graph_test PRIVATE mkfx mkrender SDL3::SDL3-static)
    target_include_directories(mkfx_gpu_graph_test PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/mkrender/shaders)
    add_test(NAME mkfx_gpu_graph_test COMMAND mkfx_gpu_graph_test)
endif()

# Broken files (mkcontract/Fuzz.h, MealKit-Contract docs/CONTRACT.md "Fuzzing")
add_executable(mkfx_fuzz tests/FuzzTests.cpp tool/Images.cpp tool/Model.cpp tool/Reaction.cpp tool/ProjectFiles.cpp)
target_include_directories(mkfx_fuzz SYSTEM PRIVATE third_party/stb third_party/cgltf)
target_link_libraries(mkfx_fuzz PRIVATE mkfx mkcontract mkkit_strings)
target_include_directories(mkfx_fuzz PRIVATE tool)
target_compile_definitions(mkfx_fuzz PRIVATE MKFX_TEST_DATA="${CMAKE_CURRENT_SOURCE_DIR}/tests/data")
add_test(NAME mkfx_fuzz COMMAND mkfx_fuzz WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})

# Effects through the game's renderer against tests/golden/tests/effects/*.png. Without a graphics card (or a screen) it says SKIP and passes
if(TARGET mkrender)
    add_test(NAME mkfx_golden COMMAND MkFx --golden --project ${CMAKE_CURRENT_SOURCE_DIR}/tests/golden)
endif()

# The window as approved in tests/window (MkKit cmake/Golden.cmake; approve a change with MKKIT_GOLDEN_UPDATE=1)
if(COMMAND mkkit_golden_test AND NOT CMAKE_CROSSCOMPILING) # RunGolden starts the program itself, past Wine
    mkkit_golden_test(mkfx_window_dark MkFx tests/window/dark.png ARGS --project ../golden --file torch --frames 40 --size 1200x760)
    mkkit_golden_test(mkfx_window_light MkFx tests/window/light.png ARGS --project ../golden --file sparks --frames 40 --size 1200x760 --theme light --command Assets)
    mkkit_golden_test(mkfx_window_settings MkFx tests/window/settings.png ARGS --project ../golden --file torch --frames 40 --size 1200x760 --theme contrast --text-size 125 --command Settings)
endif()

set(mkfx_targets MkFx mkfx_strings_test mkfx_tests mkfx_graph_tests mkfx_fuzz)
if(TARGET mkfx_gpu_graph_test)
    list(APPEND mkfx_targets mkfx_gpu_graph_test)
endif()
foreach(target ${mkfx_targets})
    if(MSVC)
        target_compile_options(${target} PRIVATE /W4 /permissive- /utf-8 /Zc:__cplusplus)
        target_compile_definitions(${target} PRIVATE _CRT_SECURE_NO_WARNINGS)
    else()
        target_compile_options(${target} PRIVATE -Wall -Wextra)
    endif()
endforeach()

# Licenses of everything linked or bundled (tools/gen_notices.ps1 writes the file): beside the program, so every package has it
configure_file(${CMAKE_CURRENT_SOURCE_DIR}/THIRD_PARTY_NOTICES.txt ${CMAKE_BINARY_DIR}/bin/THIRD_PARTY_NOTICES.txt COPYONLY)
install(FILES ${CMAKE_CURRENT_SOURCE_DIR}/THIRD_PARTY_NOTICES.txt DESTINATION .)
find_program(MK_POWERSHELL NAMES pwsh powershell)
if(MK_POWERSHELL) # fails when a dependency has no license entry or the file is out of date
    add_test(NAME mkfx_notices COMMAND ${MK_POWERSHELL} -NoProfile -ExecutionPolicy Bypass -File ${CMAKE_CURRENT_SOURCE_DIR}/tools/gen_notices.ps1 -Check)
else()
    message(STATUS "No PowerShell: the mkfx_notices test is left out")
endif()

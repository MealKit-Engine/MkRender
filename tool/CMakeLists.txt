# MkRender (exe MkRender): scene editor for MealKit .scene files. SDL3 window + mkrender + Dear ImGui (docking) + ImGuizmo.
# Build output goes to <build folder>/bin/ with the executable and the manifest mealkit-tool.txt together: put that folder in
# %LOCALAPPDATA%\MealKit\tools\render\, or open MkEditor with --tool-path <build folder>/bin and it appears in the [Tools] menu.
# Libraries (SDL3, ImGui) come from Libs.cmake, included before mkrhi.

set(imguizmo ${CMAKE_CURRENT_SOURCE_DIR}/../third_party/imguizmo/ImGuizmo.cpp)
# Tool contract (MealKit-Contract, copied into third_party/mkcontract with that repo's tools/vendor.ps1): live connection to the editor
set(MKCONTRACT_BUILD_TESTS OFF)
add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/../third_party/mkcontract ${CMAKE_CURRENT_BINARY_DIR}/mkcontract)

# Tool kit (MkKit, copied into third_party/mkkit with that repo's tools/vendor.ps1): look, widgets, language, window shell
set(MKKIT_IMGUI_TARGET mkrender_imgui)
set(MKKIT_IMNODES_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../third_party/imnodes) # the canvas of the Material Graph window (mkkit_nodes)
set(MKKIT_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../third_party/mkkit" CACHE PATH "MkKit sources (a checkout while working on both)")
add_subdirectory(${MKKIT_DIR} ${CMAKE_CURRENT_BINARY_DIR}/mkkit)

# LODs of the models in the view, made like the engine's import (ModelLod.cpp)
file(GLOB meshopt_sources ${CMAKE_CURRENT_SOURCE_DIR}/../third_party/meshoptimizer/src/*.cpp)
add_library(mkrender_meshopt STATIC ${meshopt_sources})
target_include_directories(mkrender_meshopt SYSTEM PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/../third_party/meshoptimizer/src)
if(MSVC)
    target_compile_options(mkrender_meshopt PRIVATE /W0)
else()
    target_compile_options(mkrender_meshopt PRIVATE -w)
endif()

add_executable(MkRender WIN32 main.cpp App.h AppShared.h App.cpp AppRender.cpp AppMenus.cpp AppPanels.cpp AppEditTools.cpp AppAssets.cpp Assets.h Assets.cpp PaintedFiles.h PaintedFiles.cpp PickMesh.h PickMesh.cpp Model.h Model.cpp ModelLod.h ModelLod.cpp ProjectLook.h ProjectLook.cpp Anim.h Anim.cpp Process.cpp SceneFile.h SceneFile.cpp SceneEdit.h SceneEdit.cpp SceneFilter.h SceneFilter.cpp AssetOps.h AssetOps.cpp CoeditLink.h CoeditLink.cpp CoeditApp.cpp ComposeFile.h ComposeFile.cpp MatGraph.h MatGraph.cpp MatGraphPanel.h MatGraphPanel.cpp MatPreview.h MatPreview.cpp MatCost.h MatCost.cpp Strings.h Strings.cpp ${imguizmo})
target_include_directories(MkRender PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../third_party/imguizmo)
target_link_libraries(MkRender PRIVATE mkrender mkbake mkterrain mkcontract_client mkrender_imgui mkkit mkkit_nodes mkrender_meshopt SDL3::SDL3-static)
if(NOT MSVC)
    # mkrhi (its ImGui backend) and mkrender_imgui need each other, and GNU ld reads a static library once, in order
    target_link_libraries(MkRender PRIVATE "$<LINK_GROUP:RESCAN,mkrhi,mkrender_imgui>")
endif()
target_include_directories(MkRender SYSTEM PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../third_party/cgltf ${CMAKE_CURRENT_SOURCE_DIR}/../third_party/stb)
if(MSVC)
    target_compile_options(MkRender PRIVATE /W4 /permissive- /utf-8)
    target_compile_definitions(MkRender PRIVATE _CRT_SECURE_NO_WARNINGS)
    set_source_files_properties(${imguizmo} PROPERTIES COMPILE_OPTIONS "/W0")
else()
    target_compile_options(MkRender PRIVATE -Wall -Wextra)
endif()
if(MKRHI_BACKEND STREQUAL "Vulkan")
    target_include_directories(MkRender SYSTEM PRIVATE ${MKRHI_VULKAN_INCLUDE_DIRS})
endif()
# The material graph's preview compiles with the DXC and the shader sources of this build (MatPreview.cpp)
if(MKRENDER_DXC AND NOT MKRHI_BACKEND STREQUAL "WebGPU")
    target_compile_definitions(MkRender PRIVATE MATGRAPH_DXC="${MKRENDER_DXC}" MATGRAPH_SHADERS="${CMAKE_CURRENT_SOURCE_DIR}/../shaders"
        MATGRAPH_DXC_FLAGS="${hot_flags}")
endif()
set_target_properties(MkRender PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)
foreach(config Debug Release RelWithDebInfo MinSizeRel)
    string(TOUPPER ${config} upper)
    set_target_properties(MkRender PROPERTIES RUNTIME_OUTPUT_DIRECTORY_${upper} ${CMAKE_BINARY_DIR}/bin)
endforeach()

# Manifest (version from project(mkrender VERSION ...)). exe is written without an extension, .exe is appended on Windows
set(MKRENDER_VERSION ${PROJECT_VERSION})
configure_file(mealkit-tool.txt ${CMAKE_BINARY_DIR}/bin/mealkit-tool.txt @ONLY)
if(WIN32)
    file(READ ${CMAKE_BINARY_DIR}/bin/mealkit-tool.txt manifest)
    string(REPLACE "exe MkRender\n" "exe MkRender.exe\n" manifest "${manifest}")
    file(WRITE ${CMAKE_BINARY_DIR}/bin/mealkit-tool.txt "${manifest}")
endif()

install(TARGETS MkRender RUNTIME DESTINATION .)
# Icon font (engine docs/TOOL_DESIGN.md section 2): read from beside the executable, so it is copied there and installed with it
add_custom_command(TARGET MkRender POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_if_different
    ${CMAKE_CURRENT_SOURCE_DIR}/../third_party/fluent-icons/FluentSystemIcons-Regular.ttf $<TARGET_FILE_DIR:MkRender>)
install(FILES ${CMAKE_CURRENT_SOURCE_DIR}/../third_party/fluent-icons/FluentSystemIcons-Regular.ttf DESTINATION .)
# UI font (Pretendard), read from beside the icon font
add_custom_command(TARGET MkRender POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_if_different
    ${CMAKE_CURRENT_SOURCE_DIR}/../third_party/pretendard/Pretendard-Regular.ttf
    ${CMAKE_CURRENT_SOURCE_DIR}/../third_party/pretendard/Pretendard-SemiBold.ttf $<TARGET_FILE_DIR:MkRender>)
install(FILES
    ${CMAKE_CURRENT_SOURCE_DIR}/../third_party/pretendard/Pretendard-Regular.ttf
    ${CMAKE_CURRENT_SOURCE_DIR}/../third_party/pretendard/Pretendard-SemiBold.ttf DESTINATION .)

# Every tr() text of the app has its Korean line (engine docs/TOOL_DESIGN.md section 4)
if(MKRENDER_BUILD_TESTS)
    add_executable(mkrender_strings_test ../tests/StringsTest.cpp Strings.cpp)
    target_include_directories(mkrender_strings_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(mkrender_strings_test PRIVATE mkkit_strings)
    target_compile_definitions(mkrender_strings_test PRIVATE TOOL_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
    if(MSVC)
        target_compile_options(mkrender_strings_test PRIVATE /W4 /permissive- /utf-8)
    endif()
    add_test(NAME mkrender_strings_test COMMAND mkrender_strings_test)

    # The material graph: file, links, generated HLSL (tests/MatGraphTest.cpp)
    add_executable(mkrender_matgraph_test ../tests/MatGraphTest.cpp MatGraph.cpp)
    target_include_directories(mkrender_matgraph_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_compile_features(mkrender_matgraph_test PRIVATE cxx_std_20) # links neither mkrhi nor mkrender, which would carry it
    if(MSVC)
        target_compile_options(mkrender_matgraph_test PRIVATE /W4 /permissive- /utf-8)
    else()
        target_compile_options(mkrender_matgraph_test PRIVATE -Wall -Wextra)
    endif()
    add_test(NAME mkrender_matgraph_test COMMAND mkrender_matgraph_test)

    # game.compose edits and the systems file
    add_executable(mkrender_compose_test ../tests/ComposeTest.cpp ComposeFile.cpp)
    target_include_directories(mkrender_compose_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(mkrender_compose_test PRIVATE mkrender)
    if(MSVC)
        target_compile_options(mkrender_compose_test PRIVATE /W4 /permissive- /utf-8)
    endif()
    add_test(NAME mkrender_compose_test COMMAND mkrender_compose_test WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})

    # The edit API: every kind of change, the check, undo and redo (tests/SceneEditTest.cpp)
    add_executable(mkrender_sceneedit_test ../tests/SceneEditTest.cpp SceneEdit.cpp SceneFile.cpp AssetOps.cpp PaintedFiles.cpp)
    target_include_directories(mkrender_sceneedit_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(mkrender_sceneedit_test PRIVATE mkrender mkterrain mkcontract mkkit)
    if(MSVC)
        target_compile_options(mkrender_sceneedit_test PRIVATE /W4 /permissive- /utf-8)
        target_compile_definitions(mkrender_sceneedit_test PRIVATE _CRT_SECURE_NO_WARNINGS)
    else()
        target_compile_options(mkrender_sceneedit_test PRIVATE -Wall -Wextra)
    endif()
    add_test(NAME mkrender_sceneedit_test COMMAND mkrender_sceneedit_test WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})

    # Clicking in the view: rays against a model's triangles (tests/PickMeshTest.cpp)
    add_executable(mkrender_pickmesh_test ../tests/PickMeshTest.cpp PickMesh.cpp)
    target_include_directories(mkrender_pickmesh_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(mkrender_pickmesh_test PRIVATE mkrender)
    if(MSVC)
        target_compile_options(mkrender_pickmesh_test PRIVATE /W4 /permissive- /utf-8)
        target_compile_definitions(mkrender_pickmesh_test PRIVATE _CRT_SECURE_NO_WARNINGS)
    else()
        target_compile_options(mkrender_pickmesh_test PRIVATE -Wall -Wextra)
    endif()
    add_test(NAME mkrender_pickmesh_test COMMAND mkrender_pickmesh_test WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})

    # The project's look settings and LODs in the view (tests/ProjectLookTest.cpp)
    add_executable(mkrender_projectlook_test ../tests/ProjectLookTest.cpp ProjectLook.cpp ModelLod.cpp Model.cpp Anim.cpp)
    target_include_directories(mkrender_projectlook_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_include_directories(mkrender_projectlook_test SYSTEM PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../third_party/cgltf ${CMAKE_CURRENT_SOURCE_DIR}/../third_party/stb)
    target_link_libraries(mkrender_projectlook_test PRIVATE mkrender mkrender_meshopt)
    if(MSVC)
        target_compile_options(mkrender_projectlook_test PRIVATE /W4 /permissive- /utf-8)
        target_compile_definitions(mkrender_projectlook_test PRIVATE _CRT_SECURE_NO_WARNINGS)
    else()
        target_compile_options(mkrender_projectlook_test PRIVATE -Wall -Wextra)
    endif()
    add_test(NAME mkrender_projectlook_test COMMAND mkrender_projectlook_test WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})

    # The hierarchy's search words and the selection history (tests/SceneFilterTest.cpp)
    add_executable(mkrender_scenefilter_test ../tests/SceneFilterTest.cpp SceneFilter.cpp)
    target_include_directories(mkrender_scenefilter_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(mkrender_scenefilter_test PRIVATE mkrender)
    if(MSVC)
        target_compile_options(mkrender_scenefilter_test PRIVATE /W4 /permissive- /utf-8)
        target_compile_definitions(mkrender_scenefilter_test PRIVATE _CRT_SECURE_NO_WARNINGS)
    else()
        target_compile_options(mkrender_scenefilter_test PRIVATE -Wall -Wextra)
    endif()
    add_test(NAME mkrender_scenefilter_test COMMAND mkrender_scenefilter_test WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
endif()
install(FILES ${CMAKE_BINARY_DIR}/bin/mealkit-tool.txt DESTINATION .)

# App icon on the window outside Windows, and beside the exe for the Linux .desktop entry (engine docs/TOOL_DESIGN.md section 5)
mkkit_embed_file(MkRender res/MkRender.png kAppIconPng)
install(FILES ${CMAKE_CURRENT_SOURCE_DIR}/res/MkRender.png DESTINATION .)
add_custom_command(TARGET MkRender POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_if_different ${CMAKE_CURRENT_SOURCE_DIR}/res/MkRender.png $<TARGET_FILE_DIR:MkRender>) # in the packaged bin folder
if(WIN32)
    target_sources(MkRender PRIVATE res/MkRender.rc) # app icon (engine docs/TOOL_DESIGN.md section 5)
    # rc.exe reports no dependencies: without this a regenerated icon never reaches the exe
    set_source_files_properties(res/MkRender.rc PROPERTIES OBJECT_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/res/MkRender.ico")
endif()

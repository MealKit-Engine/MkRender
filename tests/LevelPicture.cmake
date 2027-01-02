# Renders a project (SAMPLE: its folder with shots.txt, SHOT: the shot's name, default level) with MkRender and compares it with PICTURE: the sample level
# (samples/level), the placed particle effects (tests/effects_level) and a
# mixed scatter layer on a hill (tests/mix_level). Skips without a display or GPU.
# Approve what it draws now: MKKIT_GOLDEN_UPDATE=1 ctest -R level_picture, and look at the picture before committing it.
file(REMOVE_RECURSE "${OUT}")
file(COPY "${SAMPLE}/" DESTINATION "${OUT}/project")
execute_process(COMMAND "${TOOL}" --project "${OUT}/project" --lang en --render-golden "${OUT}/project/shots.txt" "${OUT}/shots"
    RESULT_VARIABLE result OUTPUT_VARIABLE output ERROR_VARIABLE output TIMEOUT 200)
if(NOT SHOT)
    set(SHOT level)
endif()
set(now "${OUT}/shots/${SHOT}.png")
if(NOT EXISTS "${now}")
    if("${output}" MATCHES "No available video device|SDL_CreateWindow|SDL_Init|No GPU|no suitable|The renderer could not start")
        message("SKIP: no display or GPU")
        return()
    endif()
    message(FATAL_ERROR "MkRender saved no picture (exit code ${result}):\n${output}")
endif()
if("$ENV{MKKIT_GOLDEN_UPDATE}" STREQUAL "1")
    file(COPY_FILE "${now}" "${PICTURE}" ONLY_IF_DIFFERENT)
    message(STATUS "Approved ${PICTURE}")
    return()
endif()
execute_process(COMMAND "${COMPARE}" "${PICTURE}" "${now}" "${OUT}/diff.png" 1.0 RESULT_VARIABLE result OUTPUT_VARIABLE output ERROR_VARIABLE output)
message(STATUS "${output}")
if(NOT result EQUAL 0)
    message(FATAL_ERROR "The scene doesn't look like ${PICTURE}. Now: ${now}, differences: ${OUT}/diff.png")
endif()

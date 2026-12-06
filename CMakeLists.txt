# PlonkWatch: top-level ESP-IDF project file.
# Build with ESP-IDF v6.0.2:  idf.py set-target esp32s3 && idf.py build
cmake_minimum_required(VERSION 3.16)

# apps/ holds every built-in app as one component (see docs/adding-an-app.md).
set(EXTRA_COMPONENT_DIRS apps)

# Panel re-init lives in the gitignored Waveshare BSP. Apply it before the
# sources are compiled. See tools/apply_bsp_panel_patch.sh.
execute_process(
    COMMAND bash "${CMAKE_CURRENT_LIST_DIR}/tools/apply_bsp_panel_patch.sh"
    RESULT_VARIABLE bsp_patch_rc
)
if(NOT bsp_patch_rc EQUAL 0)
    message(FATAL_ERROR "BSP panel patch failed (${bsp_patch_rc})")
endif()

include($ENV{IDF_PATH}/tools/cmake/project.cmake)

project(plonkwatch)

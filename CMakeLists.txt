# PlonkWatch: top-level ESP-IDF project file.
# Build with ESP-IDF v6.0.2:  idf.py build
# (The target chip, esp32s3, comes from CONFIG_IDF_TARGET in sdkconfig.defaults.)
cmake_minimum_required(VERSION 3.16)

# apps/ holds every built-in app as one component (see docs/adding-an-app.md).
set(EXTRA_COMPONENT_DIRS apps)

include($ENV{IDF_PATH}/tools/cmake/project.cmake)

project(plonkwatch)

# The component manager downloads managed_components/ inside project().
# Patch after that, or a clean tree compiles the unpatched BSP and the
# panel helpers in screen.c do not exist. A second build does not reconfigure.
set(BSP_PANEL_C "${CMAKE_CURRENT_LIST_DIR}/managed_components/waveshare__esp32_s3_touch_amoled_2_06/esp32_s3_touch_amoled_2_06.c")
if(EXISTS "${BSP_PANEL_C}")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${BSP_PANEL_C}")
endif()
execute_process(
    COMMAND bash "${CMAKE_CURRENT_LIST_DIR}/tools/apply_bsp_panel_patch.sh"
    RESULT_VARIABLE bsp_patch_rc
)
if(NOT bsp_patch_rc EQUAL 0)
    message(FATAL_ERROR "BSP panel patch failed (${bsp_patch_rc})")
endif()

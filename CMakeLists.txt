# PlonkWatch: top-level ESP-IDF project file.
# Build with ESP-IDF v6.0.2:  idf.py set-target esp32s3 && idf.py build
cmake_minimum_required(VERSION 3.16)

# apps/ holds every built-in app as one component (see docs/adding-an-app.md).
set(EXTRA_COMPONENT_DIRS apps)

include($ENV{IDF_PATH}/tools/cmake/project.cmake)

project(plonkwatch)

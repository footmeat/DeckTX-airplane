cmake_minimum_required(VERSION 3.20 FATAL_ERROR)

project(DeckTX LANGUAGES CXX C VERSION 1.0.0)

# Dependencies
set(BUILD_TESTS OFF)
set(BUILD_SHARED_LIBS OFF)

# CPM
include(external/CPM.cmake)

CPMAddPackage("gh:fmtlib/fmt#11.0.1")
CPMAddPackage("gh:libsdl-org/SDL#9406a9d527fc4436ade12ca3ce1e6c2e617e8ead")

# IMGUI
include(external/imgui.cmake)

# DeckTX
add_executable(DeckTX src/main.cpp src/crsf/crsf.cpp src/serial/serial.cpp src/qrcodegen/qrcodegen.cpp)
target_include_directories(DeckTX PRIVATE src)

# Airplane build version and where it looks for updates. DECKTX_UPDATE_REPO is the GitHub "owner/repository" whose
# "updates" branch holds update.txt; leave it empty for a build that doesn't update itself.
set(DECKTX_AIRPLANE_VERSION 16 CACHE STRING "Airplane build version number")
set(DECKTX_UPDATE_REPO "footmeat/DeckTX-airplane" CACHE STRING "GitHub owner/repository that publishes updates (empty: no updates)")
if(DECKTX_UPDATE_REPO)
    set(DECKTX_UPDATE_URL "https://raw.githubusercontent.com/${DECKTX_UPDATE_REPO}/updates/update.txt")
else()
    set(DECKTX_UPDATE_URL "")
endif()
target_sources(DeckTX PRIVATE src/update/updater.cpp src/ui/theme.cpp src/ui/font_data.cpp src/ui/instruments.cpp src/map/tiles.cpp)
# Flying helpers: sound, the flight log, and video recording (minih264 and minimp4 are C).
target_sources(DeckTX PRIVATE src/audio/player.cpp src/audio/voice_clips.cpp src/flight_log.cpp src/video/recorder.cpp src/video/h264_encoder.c src/video/mp4_writer.c)
target_compile_definitions(DeckTX PRIVATE DECKTX_AIRPLANE_VERSION=${DECKTX_AIRPLANE_VERSION} DECKTX_UPDATE_URL="${DECKTX_UPDATE_URL}")

set_property(TARGET DeckTX PROPERTY CXX_STANDARD 23)
target_link_libraries(DeckTX fmt imgui SDL3::SDL3)

if(WIN32)
    # SetupAPI lists COM ports.
    target_link_libraries(DeckTX setupapi winhttp)
    # The bundled Dear ImGui backend still uses SDL's old name for this function.
    target_compile_definitions(imgui PRIVATE SDL_GetProperty=SDL_GetPointerProperty)
endif()

if(MINGW)
    # One self-contained .exe with no console window.
    target_link_options(DeckTX PRIVATE -static -static-libgcc -static-libstdc++ -mwindows)
endif()

# Install
if(WIN32 AND CMAKE_INSTALL_PREFIX_INITIALIZED_TO_DEFAULT)
    set(CMAKE_INSTALL_PREFIX "${CMAKE_BINARY_DIR}/install" CACHE PATH "Default install path" FORCE)
endif()

install(TARGETS DeckTX DESTINATION "${CMAKE_INSTALL_PREFIX}")
install(FILES "${PROJECT_SOURCE_DIR}/LICENSE" "${PROJECT_SOURCE_DIR}/README.md" DESTINATION "${CMAKE_INSTALL_PREFIX}")
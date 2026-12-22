cmake_minimum_required(VERSION 3.16)

# -----------------------------
# Project
# -----------------------------
project(CivVIReplay VERSION 1.0 LANGUAGES C CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Force static or multi-threaded CRT (adjust to /MT or /MD if needed)
if(MSVC)
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded" CACHE STRING "" FORCE)
endif()

# -----------------------------
# Sources
# -----------------------------
# All project source files
file(GLOB_RECURSE SOURCES CONFIGURE_DEPENDS ${PROJECT_SOURCE_DIR}/src/*.cpp)

# ImGui sources
set(IMGUI_SOURCES
    ${PROJECT_SOURCE_DIR}/external/ImGui/imgui.cpp
    ${PROJECT_SOURCE_DIR}/external/ImGui/imgui_draw.cpp
    ${PROJECT_SOURCE_DIR}/external/ImGui/imgui_widgets.cpp
    ${PROJECT_SOURCE_DIR}/external/ImGui/imgui_tables.cpp
    ${PROJECT_SOURCE_DIR}/external/ImGui/backends/imgui_impl_opengl3.cpp
    ${PROJECT_SOURCE_DIR}/external/ImGui/backends/imgui_impl_glfw.cpp
)

# sqlite sources
set(SQLITE_SOURCES
    ${PROJECT_SOURCE_DIR}/external/sqlite/sqlite3.c
    ${PROJECT_SOURCE_DIR}/external/sqlite/shell.c
)

# -----------------------------
# External libraries
# -----------------------------
add_subdirectory(external/ZLib)

# -----------------------------
# Embedded asset bundle
# -----------------------------
# The runtime folders and the default preset are packed into a zip that is
# linked into the executable as an RCDATA resource (id 201), so the build
# output is one self-contained exe. On startup PrepareBundleAssets() unpacks
# the archive next to the exe (or into %LOCALAPPDATA%\CivVIReplay when that
# folder is read-only) and switches the working directory there.
set(BUNDLE_ID 201)
set(BUNDLE_STAGE "${CMAKE_BINARY_DIR}/bundle_stage")
set(BUNDLE_ZIP "${CMAKE_BINARY_DIR}/civreplay_assets.zip")
set(BUNDLE_RC "${CMAKE_BINARY_DIR}/embedded_bundle.rc")
file(GLOB_RECURSE BUNDLE_ASSET_FILES
    "${PROJECT_SOURCE_DIR}/assets/font/*"
    "${PROJECT_SOURCE_DIR}/assets/image/*"
    "${PROJECT_SOURCE_DIR}/assets/shader/*")
add_custom_command(
    OUTPUT "${BUNDLE_ZIP}" "${BUNDLE_RC}"
    COMMAND ${CMAKE_COMMAND} -E rm -rf "${BUNDLE_STAGE}"
    COMMAND ${CMAKE_COMMAND} -E make_directory "${BUNDLE_STAGE}"
    COMMAND ${CMAKE_COMMAND} -E copy_directory "${PROJECT_SOURCE_DIR}/assets/font" "${BUNDLE_STAGE}/font"
    COMMAND ${CMAKE_COMMAND} -E copy_directory "${PROJECT_SOURCE_DIR}/assets/image" "${BUNDLE_STAGE}/image"
    COMMAND ${CMAKE_COMMAND} -E copy_directory "${PROJECT_SOURCE_DIR}/assets/shader" "${BUNDLE_STAGE}/shader"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${PROJECT_SOURCE_DIR}/viewer_preset.ini" "${BUNDLE_STAGE}/viewer_preset.ini"
    COMMAND ${CMAKE_COMMAND} -E chdir "${BUNDLE_STAGE}" ${CMAKE_COMMAND} -E tar cf "${BUNDLE_ZIP}" --format=zip -- font image shader viewer_preset.ini
    COMMAND ${CMAKE_COMMAND} "-DZIP_FILE=${BUNDLE_ZIP}" "-DRC_FILE=${BUNDLE_RC}" "-DRC_ID=${BUNDLE_ID}" -P "${PROJECT_SOURCE_DIR}/cmake/make_bundle_rc.cmake"
    DEPENDS ${BUNDLE_ASSET_FILES} "${PROJECT_SOURCE_DIR}/viewer_preset.ini" "${PROJECT_SOURCE_DIR}/cmake/make_bundle_rc.cmake"
    COMMENT "Packing runtime assets for the single-file executable"
    VERBATIM
)
add_custom_target(CivVIReplayAssets DEPENDS "${BUNDLE_ZIP}" "${BUNDLE_RC}")

# -----------------------------
# Executable
# -----------------------------
add_executable(${PROJECT_NAME} ${SOURCES} ${IMGUI_SOURCES} ${SQLITE_SOURCES} assets/resources/CivVIReplay.rc "${BUNDLE_RC}" "src/Database.cpp" "src/CivVIDatabase.cpp" "include/Database.h" "include/CivVIDatabase.h")
add_dependencies(${PROJECT_NAME} CivVIReplayAssets)

# Force proper C++ linkage and subsystem
set_target_properties(${PROJECT_NAME} PROPERTIES
    LINKER_LANGUAGE CXX
    WIN32_EXECUTABLE OFF
    LINK_FLAGS "/SUBSYSTEM:WINDOWS"
)

# -----------------------------
# Include directories
# -----------------------------
target_include_directories(${PROJECT_NAME} PRIVATE
    ${PROJECT_SOURCE_DIR}/include
    ${PROJECT_SOURCE_DIR}/external
    ${PROJECT_SOURCE_DIR}/external/imgui
    ${PROJECT_SOURCE_DIR}/external/ImGui/backends
    ${PROJECT_SOURCE_DIR}/external/sqlite
)

# -----------------------------
# Libraries
# -----------------------------
target_link_libraries(${PROJECT_NAME} PRIVATE
    zlib
    ${PROJECT_SOURCE_DIR}/lib/glfw3_mt.lib
    opengl32
)

# -----------------------------
# Compile definitions
# -----------------------------
target_compile_definitions(${PROJECT_NAME} PRIVATE
    _SILENCE_EXPERIMENTAL_FILESYSTEM_DEPRECATION_WARNING
)

# -----------------------------
# Source encoding
# -----------------------------
# The files that hold Chinese UI strings (the Game panel, the file browser and
# the parser error messages) are compiled with /utf-8, because ImGui expects
# UTF-8 while MSVC would otherwise read them in the local ANSI code page.
# Keeping it per file leaves the other sources untouched
if(MSVC)
    set_source_files_properties(${PROJECT_SOURCE_DIR}/src/Viewer.cpp
        ${PROJECT_SOURCE_DIR}/src/CityNamesZh.cpp
        ${PROJECT_SOURCE_DIR}/src/CivVIState.cpp
        ${PROJECT_SOURCE_DIR}/src/SaveLoader.cpp
        ${PROJECT_SOURCE_DIR}/src/ImGuiFileBrowser.cpp
        PROPERTIES COMPILE_OPTIONS "/utf-8")
endif()

# -----------------------------
# Copy runtime assets
# -----------------------------
set(ASSET_FOLDERS font image shader)
foreach(FOLDER ${ASSET_FOLDERS})
    add_custom_command(TARGET ${PROJECT_NAME} POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_directory
        "${PROJECT_SOURCE_DIR}/assets/${FOLDER}"
        "$<TARGET_FILE_DIR:${PROJECT_NAME}>/${FOLDER}"
        COMMENT "Copying ${FOLDER} to output directory"
    )
endforeach()

# default view preset : the project preset is deployed next to the exe and
# read at startup, so a fresh build opens with the same look as the author's
# build. Saving a preset from the Navigation panel overwrites the copy in the
# output directory, the source file stays untouched
if(EXISTS "${PROJECT_SOURCE_DIR}/viewer_preset.ini")
    add_custom_command(TARGET ${PROJECT_NAME} POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${PROJECT_SOURCE_DIR}/viewer_preset.ini"
        "$<TARGET_FILE_DIR:${PROJECT_NAME}>/viewer_preset.ini"
        COMMENT "Copying default viewer_preset.ini to output directory"
    )
endif()
cmake_minimum_required(VERSION 3.23)
project(CyAudioLab VERSION 0.1.3 LANGUAGES CXX)

include(GNUInstallDirs)
include(CMakePackageConfigHelpers)
include(GenerateExportHeader)
list(PREPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")

option(CYAUDIOLAB_BUILD_TESTS "Build CyAudioLab integration tests" ${PROJECT_IS_TOP_LEVEL})
option(CYAUDIOLAB_BUILD_UI "Build the reusable CyUI panels" OFF)
option(CYAUDIOLAB_BUILD_APP "Build the standalone CyAudioLab application" OFF)
option(CYAUDIOLAB_BUILD_TOOLS "Build the built-in plugins (requires CyDSP)" OFF)
option(CYAUDIOLAB_ENABLE_MODEL_DOWNLOADS "Enable the built-in HTTPS model transport" ON)
option(CYAUDIOLAB_ENABLE_ONNX "Enable the ONNX Runtime CPU waveform backend" OFF)
option(CYAUDIOLAB_ENABLE_C2PA "Enable verification with the official C2PA SDK" OFF)
option(CYAUDIOLAB_BUILD_MCP "Build the optional CyMCPSDK 0.8 integration" OFF)
option(CYAUDIOLAB_BUILD_MCP_SERVER "Build the native MCP stdio server" ${CYAUDIOLAB_BUILD_APP})

find_package(FFmpeg REQUIRED)
find_path(CYAUDIOLAB_JSON_INCLUDE_DIR NAMES nlohmann/json.hpp REQUIRED)

add_library(cy_audio_lab
    src/audio.cpp
    src/analysis.cpp
    src/comparison.cpp
    src/c2pa_verification.cpp
    src/discontinuities.cpp
    src/evidence.cpp
    src/reproduction.cpp
    src/mp3_inspection.cpp
    src/models.cpp
    src/onnx.cpp
    src/operation.cpp
    src/plugin.cpp
    src/speech_detection.cpp
)
add_library(CyAudioLab::Core ALIAS cy_audio_lab)
set_target_properties(cy_audio_lab PROPERTIES
    EXPORT_NAME Core
    CXX_STANDARD_REQUIRED YES
    CXX_EXTENSIONS NO
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN YES
    VERSION ${PROJECT_VERSION}
    SOVERSION ${PROJECT_VERSION_MAJOR}
)
target_compile_features(cy_audio_lab PUBLIC cxx_std_20)
target_compile_definitions(cy_audio_lab PRIVATE CYAUDIOLAB_VERSION="${PROJECT_VERSION}")
target_include_directories(cy_audio_lab
    PUBLIC
        "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>"
        "$<BUILD_INTERFACE:${CMAKE_CURRENT_BINARY_DIR}/generated>"
        "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>"
)
target_include_directories(cy_audio_lab SYSTEM PRIVATE "${CYAUDIOLAB_JSON_INCLUDE_DIR}")
file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/generated/cy_audio_lab")
generate_export_header(cy_audio_lab
    EXPORT_MACRO_NAME CYAUDIOLAB_API
    EXPORT_FILE_NAME "${CMAKE_CURRENT_BINARY_DIR}/generated/cy_audio_lab/export.hpp"
)
get_target_property(cy_audio_lab_type cy_audio_lab TYPE)
if(cy_audio_lab_type STREQUAL "STATIC_LIBRARY")
    target_compile_definitions(cy_audio_lab PUBLIC CY_AUDIO_LAB_STATIC_DEFINE)
endif()
target_link_libraries(cy_audio_lab PRIVATE FFmpeg::FFmpeg ${CMAKE_DL_LIBS})

if(CYAUDIOLAB_ENABLE_ONNX)
    find_package(OnnxRuntime REQUIRED)
    target_compile_definitions(cy_audio_lab PRIVATE CYAUDIOLAB_ONNX)
    target_link_libraries(cy_audio_lab PRIVATE OnnxRuntime::OnnxRuntime)
endif()

if(CYAUDIOLAB_ENABLE_C2PA)
    find_package(C2PA REQUIRED)
    target_compile_definitions(cy_audio_lab PRIVATE CYAUDIOLAB_C2PA)
    target_link_libraries(cy_audio_lab PRIVATE C2PA::C2PA)
endif()

set(CYAUDIOLAB_PACKAGE_NEEDS_CURL OFF)
if(CYAUDIOLAB_ENABLE_MODEL_DOWNLOADS)
    target_compile_definitions(cy_audio_lab PRIVATE CYAUDIOLAB_MODEL_DOWNLOADS)
    if(WIN32)
        target_link_libraries(cy_audio_lab PRIVATE winhttp)
    else()
        find_package(CURL 7.63 REQUIRED)
        target_link_libraries(cy_audio_lab PRIVATE CURL::libcurl)
        if(cy_audio_lab_type STREQUAL "STATIC_LIBRARY")
            set(CYAUDIOLAB_PACKAGE_NEEDS_CURL ON)
        endif()
    endif()
endif()

if(MSVC)
    target_compile_options(cy_audio_lab PRIVATE /W4 /permissive- /utf-8)
else()
    target_compile_options(cy_audio_lab PRIVATE -Wall -Wextra -Wpedantic)
endif()

set(cy_package_dir "${CMAKE_INSTALL_LIBDIR}/cmake/CyAudioLab")
install(TARGETS cy_audio_lab EXPORT CyAudioLabTargets)
install(DIRECTORY include/cy_audio_lab DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}")
install(FILES "${CMAKE_CURRENT_BINARY_DIR}/generated/cy_audio_lab/export.hpp"
    DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}/cy_audio_lab")
configure_package_config_file(cmake/CyAudioLabConfig.cmake.in
    "${CMAKE_CURRENT_BINARY_DIR}/CyAudioLabConfig.cmake"
    INSTALL_DESTINATION "${cy_package_dir}")
write_basic_package_version_file("${CMAKE_CURRENT_BINARY_DIR}/CyAudioLabConfigVersion.cmake"
    COMPATIBILITY SameMinorVersion)
install(EXPORT CyAudioLabTargets NAMESPACE CyAudioLab:: DESTINATION "${cy_package_dir}")
install(FILES
    "${CMAKE_CURRENT_BINARY_DIR}/CyAudioLabConfig.cmake"
    "${CMAKE_CURRENT_BINARY_DIR}/CyAudioLabConfigVersion.cmake"
    cmake/FindFFmpeg.cmake
    cmake/FindC2PA.cmake
    cmake/FindOnnxRuntime.cmake
    DESTINATION "${cy_package_dir}")
install(FILES LICENSE DESTINATION "${CMAKE_INSTALL_DATADIR}/licenses/CyAudioLab")

if(CYAUDIOLAB_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()

if((CYAUDIOLAB_BUILD_TOOLS OR CYAUDIOLAB_BUILD_APP) AND NOT TARGET CyAudioLab::Tools)
    set(CYAUDIOLAB_TOOLS_BUILD_TESTS ${CYAUDIOLAB_BUILD_TESTS})
    add_subdirectory(tools)
endif()
if((CYAUDIOLAB_BUILD_UI OR CYAUDIOLAB_BUILD_APP) AND NOT TARGET CyAudioLab::UI)
    add_subdirectory(ui)
endif()
if(CYAUDIOLAB_BUILD_APP)
    add_subdirectory(app)
endif()
if(CYAUDIOLAB_BUILD_MCP OR CYAUDIOLAB_BUILD_MCP_SERVER)
    add_subdirectory(mcp)
endif()

if(PROJECT_IS_TOP_LEVEL)
    set(CPACK_PACKAGE_NAME "${PROJECT_NAME}")
    set(CPACK_PACKAGE_VERSION "${PROJECT_VERSION}")
    set(CPACK_RESOURCE_FILE_LICENSE "${CMAKE_CURRENT_SOURCE_DIR}/LICENSE")
    set(CPACK_PACKAGE_CHECKSUM SHA256)
    set(CPACK_VERBATIM_VARIABLES ON)
    set(CPACK_SOURCE_GENERATOR "ZIP;TGZ")
    set(CPACK_SOURCE_PACKAGE_FILE_NAME "${PROJECT_NAME}-${PROJECT_VERSION}")
    set(CPACK_SOURCE_IGNORE_FILES
        "/[.]git/" "/[.]vs/" "/[.]agents/" "/[.]codex/" "/[.]aws/"
        "/build/" "/build-[^/]+/" "/cmake-build-[^/]+/" "/out/"
        "/[.]CyDocBuild/(node_modules|[.]cache|internal)/"
        "/CMakeUserPresets[.]json$" "/[.]git$" "[.]onnx$"
    )
    include(CPack)
endif()

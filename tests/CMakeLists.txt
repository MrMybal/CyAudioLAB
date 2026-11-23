add_executable(cy_audio_lab_tests core.cpp)
target_link_libraries(cy_audio_lab_tests PRIVATE CyAudioLab::Core)
set_target_properties(cy_audio_lab_tests PROPERTIES CXX_EXTENSIONS OFF)
add_test(NAME cy_audio_lab.core COMMAND cy_audio_lab_tests "${CMAKE_CURRENT_BINARY_DIR}")

add_executable(cy_audio_lab_large_file_test large_file.cpp)
target_link_libraries(cy_audio_lab_large_file_test PRIVATE CyAudioLab::Core)
set_target_properties(cy_audio_lab_large_file_test PROPERTIES CXX_EXTENSIONS OFF)
add_test(NAME cy_audio_lab.large_file COMMAND cy_audio_lab_large_file_test "${CMAKE_CURRENT_BINARY_DIR}/large_file")
set_tests_properties(cy_audio_lab.large_file PROPERTIES TIMEOUT 120)

if(PROJECT_IS_TOP_LEVEL AND NOT CMAKE_CROSSCOMPILING)
    if(DEFINED CMAKE_MSVC_RUNTIME_LIBRARY)
        set(consumer_forward_runtime ON)
    else()
        set(consumer_forward_runtime OFF)
    endif()
    configure_file(install_consumer.cmake.in install_consumer.cmake @ONLY)
    add_test(NAME cy_audio_lab.installed_consumer COMMAND "${CMAKE_COMMAND}"
        "-Dconfig=$<CONFIG>" -P "${CMAKE_CURRENT_BINARY_DIR}/install_consumer.cmake")
    set_tests_properties(cy_audio_lab.installed_consumer PROPERTIES TIMEOUT 180)
endif()

add_executable(cy_audio_lab_reproduction_test reproduction.cpp)
target_link_libraries(cy_audio_lab_reproduction_test PRIVATE CyAudioLab::Core)
set_target_properties(cy_audio_lab_reproduction_test PROPERTIES CXX_EXTENSIONS OFF)
add_test(NAME cy_audio_lab.reproduction COMMAND "${CMAKE_COMMAND}"
    "-Dtester=$<TARGET_FILE:cy_audio_lab_reproduction_test>"
    "-Doutput_dir=${CMAKE_CURRENT_BINARY_DIR}/reproduction"
    -P "${CMAKE_CURRENT_SOURCE_DIR}/reproduction.cmake")
add_test(NAME cy_audio_lab.lsb_reproduction COMMAND "${CMAKE_COMMAND}"
    "-Dtester=$<TARGET_FILE:cy_audio_lab_reproduction_test>"
    "-Doutput_dir=${CMAKE_CURRENT_BINARY_DIR}/lsb_reproduction"
    "-Dphase_suffix=-lsb"
    -P "${CMAKE_CURRENT_SOURCE_DIR}/reproduction.cmake")
add_test(NAME cy_audio_lab.enf_reproduction COMMAND "${CMAKE_COMMAND}"
    "-Dtester=$<TARGET_FILE:cy_audio_lab_reproduction_test>"
    "-Doutput_dir=${CMAKE_CURRENT_BINARY_DIR}/enf_reproduction"
    "-Dphase_suffix=-enf"
    -P "${CMAKE_CURRENT_SOURCE_DIR}/reproduction.cmake")
add_test(NAME cy_audio_lab.dtmf_reproduction COMMAND "${CMAKE_COMMAND}"
    "-Dtester=$<TARGET_FILE:cy_audio_lab_reproduction_test>"
    "-Doutput_dir=${CMAKE_CURRENT_BINARY_DIR}/dtmf_reproduction"
    "-Dphase_suffix=-dtmf"
    -P "${CMAKE_CURRENT_SOURCE_DIR}/reproduction.cmake")
add_test(NAME cy_audio_lab.spectrogram_reproduction COMMAND "${CMAKE_COMMAND}"
    "-Dtester=$<TARGET_FILE:cy_audio_lab_reproduction_test>"
    "-Doutput_dir=${CMAKE_CURRENT_BINARY_DIR}/spectrogram_reproduction"
    "-Dphase_suffix=-spectrogram"
    -P "${CMAKE_CURRENT_SOURCE_DIR}/reproduction.cmake")
add_test(NAME cy_audio_lab.waveform_reproduction COMMAND "${CMAKE_COMMAND}"
    "-Dtester=$<TARGET_FILE:cy_audio_lab_reproduction_test>"
    "-Doutput_dir=${CMAKE_CURRENT_BINARY_DIR}/waveform_reproduction"
    "-Dphase_suffix=-waveform"
    -P "${CMAKE_CURRENT_SOURCE_DIR}/reproduction.cmake")
add_test(NAME cy_audio_lab.spectral_peaks_reproduction COMMAND "${CMAKE_COMMAND}"
    "-Dtester=$<TARGET_FILE:cy_audio_lab_reproduction_test>"
    "-Doutput_dir=${CMAKE_CURRENT_BINARY_DIR}/spectral_peaks_reproduction"
    "-Dphase_suffix=-spectral-peaks"
    -P "${CMAKE_CURRENT_SOURCE_DIR}/reproduction.cmake")
add_test(NAME cy_audio_lab.filtered_excerpt_reproduction COMMAND "${CMAKE_COMMAND}"
    "-Dtester=$<TARGET_FILE:cy_audio_lab_reproduction_test>"
    "-Doutput_dir=${CMAKE_CURRENT_BINARY_DIR}/filtered_excerpt_reproduction"
    "-Dphase_suffix=-filtered-excerpt"
    -P "${CMAKE_CURRENT_SOURCE_DIR}/reproduction.cmake")
add_test(NAME cy_audio_lab.channel_stats_reproduction COMMAND "${CMAKE_COMMAND}"
    "-Dtester=$<TARGET_FILE:cy_audio_lab_reproduction_test>"
    "-Doutput_dir=${CMAKE_CURRENT_BINARY_DIR}/channel_stats_reproduction"
    "-Dphase_suffix=-channel-stats"
    -P "${CMAKE_CURRENT_SOURCE_DIR}/reproduction.cmake")
add_test(NAME cy_audio_lab.channel_excerpt_reproduction COMMAND "${CMAKE_COMMAND}"
    "-Dtester=$<TARGET_FILE:cy_audio_lab_reproduction_test>"
    "-Doutput_dir=${CMAKE_CURRENT_BINARY_DIR}/channel_excerpt_reproduction"
    "-Dphase_suffix=-channel-excerpts"
    -P "${CMAKE_CURRENT_SOURCE_DIR}/reproduction.cmake")
add_test(NAME cy_audio_lab.welch_reproduction COMMAND "${CMAKE_COMMAND}"
    "-Dtester=$<TARGET_FILE:cy_audio_lab_reproduction_test>"
    "-Doutput_dir=${CMAKE_CURRENT_BINARY_DIR}/welch_reproduction"
    "-Dphase_suffix=-welch"
    -P "${CMAKE_CURRENT_SOURCE_DIR}/reproduction.cmake")
add_test(NAME cy_audio_lab.anomaly_reproduction COMMAND "${CMAKE_COMMAND}"
    "-Dtester=$<TARGET_FILE:cy_audio_lab_reproduction_test>"
    "-Doutput_dir=${CMAKE_CURRENT_BINARY_DIR}/anomaly_reproduction"
    "-Dphase_suffix=-anomalies"
    -P "${CMAKE_CURRENT_SOURCE_DIR}/reproduction.cmake")
add_test(NAME cy_audio_lab.annotation_restoration COMMAND "${CMAKE_COMMAND}"
    "-Dtester=$<TARGET_FILE:cy_audio_lab_reproduction_test>"
    "-Doutput_dir=${CMAKE_CURRENT_BINARY_DIR}/annotation_restoration"
    "-Dphase_suffix=-annotations"
    -P "${CMAKE_CURRENT_SOURCE_DIR}/reproduction.cmake")
add_test(NAME cy_audio_lab.history_restoration COMMAND "${CMAKE_COMMAND}"
    "-Dtester=$<TARGET_FILE:cy_audio_lab_reproduction_test>"
    "-Doutput_dir=${CMAKE_CURRENT_BINARY_DIR}/history_restoration"
    "-Dphase_suffix=-history"
    -P "${CMAKE_CURRENT_SOURCE_DIR}/reproduction.cmake")
add_test(NAME cy_audio_lab.full_reproduction COMMAND "${CMAKE_COMMAND}"
    "-Dtester=$<TARGET_FILE:cy_audio_lab_reproduction_test>"
    "-Doutput_dir=${CMAKE_CURRENT_BINARY_DIR}/full_reproduction"
    "-Dphase_suffix=-full-replay"
    -P "${CMAKE_CURRENT_SOURCE_DIR}/reproduction.cmake")

add_executable(cy_audio_lab_comparison_test comparison.cpp)
target_link_libraries(cy_audio_lab_comparison_test PRIVATE CyAudioLab::Core)
set_target_properties(cy_audio_lab_comparison_test PROPERTIES CXX_EXTENSIONS OFF)
add_test(NAME cy_audio_lab.comparison COMMAND "${CMAKE_COMMAND}"
    "-Dtester=$<TARGET_FILE:cy_audio_lab_comparison_test>"
    "-Doutput_dir=${CMAKE_CURRENT_BINARY_DIR}/comparison"
    -P "${CMAKE_CURRENT_SOURCE_DIR}/reproduction.cmake")

if(CYAUDIOLAB_ENABLE_C2PA)
    find_program(CYAUDIOLAB_C2PATOOL_EXECUTABLE NAMES c2patool)
    find_program(CYAUDIOLAB_OPENSSL_EXECUTABLE NAMES openssl)
    if(CYAUDIOLAB_C2PATOOL_EXECUTABLE AND CYAUDIOLAB_OPENSSL_EXECUTABLE)
        add_executable(cy_audio_lab_c2pa_test c2pa.cpp)
        target_link_libraries(cy_audio_lab_c2pa_test PRIVATE CyAudioLab::Core)
        set_target_properties(cy_audio_lab_c2pa_test PROPERTIES CXX_EXTENSIONS OFF)
        add_test(NAME cy_audio_lab.c2pa COMMAND "${CMAKE_COMMAND}"
            "-Dtester=$<TARGET_FILE:cy_audio_lab_c2pa_test>"
            "-Dc2patool=${CYAUDIOLAB_C2PATOOL_EXECUTABLE}"
            "-Dopenssl=${CYAUDIOLAB_OPENSSL_EXECUTABLE}"
            "-Doutput_dir=${CMAKE_CURRENT_BINARY_DIR}/c2pa"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/c2pa.cmake")
    endif()
endif()

set(CYAUDIOLAB_FFMPEG_EXECUTABLE "" CACHE FILEPATH "FFmpeg executable for codec integration tests")
if(CYAUDIOLAB_FFMPEG_EXECUTABLE)
    add_test(NAME cy_audio_lab.formats COMMAND "${CMAKE_COMMAND}"
        "-Dffmpeg=${CYAUDIOLAB_FFMPEG_EXECUTABLE}"
        "-Dtester=$<TARGET_FILE:cy_audio_lab_tests>"
        "-Doutput_dir=${CMAKE_CURRENT_BINARY_DIR}/formats"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/formats.cmake")
    add_executable(cy_audio_lab_discontinuity_test discontinuities.cpp)
    target_link_libraries(cy_audio_lab_discontinuity_test PRIVATE CyAudioLab::Core)
    set_target_properties(cy_audio_lab_discontinuity_test PROPERTIES CXX_EXTENSIONS OFF)
    add_test(NAME cy_audio_lab.discontinuities COMMAND "${CMAKE_COMMAND}"
        "-Dffmpeg=${CYAUDIOLAB_FFMPEG_EXECUTABLE}"
        "-Dtester=$<TARGET_FILE:cy_audio_lab_discontinuity_test>"
        "-Doutput_dir=${CMAKE_CURRENT_BINARY_DIR}/discontinuities"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/discontinuities.cmake")
    add_executable(cy_audio_lab_encoding_test encoding.cpp)
    target_link_libraries(cy_audio_lab_encoding_test PRIVATE CyAudioLab::Core)
    set_target_properties(cy_audio_lab_encoding_test PROPERTIES CXX_EXTENSIONS OFF)
    add_test(NAME cy_audio_lab.encoding COMMAND "${CMAKE_COMMAND}"
        "-Dffmpeg=${CYAUDIOLAB_FFMPEG_EXECUTABLE}"
        "-Dtester=$<TARGET_FILE:cy_audio_lab_encoding_test>"
        "-Doutput_dir=${CMAKE_CURRENT_BINARY_DIR}/encoding"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/encoding.cmake")
endif()

option(CYAUDIOLAB_TEST_SPEECH_ONLINE "Download the pinned speech model in CTest" OFF)
set(CYAUDIOLAB_TEST_SPEECH_MODEL "" CACHE FILEPATH "Pinned AASIST ONNX file for the offline case replay test")
set(CYAUDIOLAB_TEST_SPEECH_AUDIO "" CACHE FILEPATH "Optional speech WAV for the offline case replay test")
if(CYAUDIOLAB_TEST_SPEECH_ONLINE AND (NOT CYAUDIOLAB_ENABLE_ONNX OR NOT CYAUDIOLAB_ENABLE_MODEL_DOWNLOADS))
    message(FATAL_ERROR "The online speech test requires ONNX and the built-in model download transport")
endif()
if(CYAUDIOLAB_ENABLE_ONNX)
    add_executable(cy_audio_lab_speech_test speech_model.cpp)
    target_link_libraries(cy_audio_lab_speech_test PRIVATE CyAudioLab::Core)
    set_target_properties(cy_audio_lab_speech_test PROPERTIES CXX_EXTENSIONS OFF)
    if(CYAUDIOLAB_TEST_SPEECH_ONLINE)
        add_test(NAME cy_audio_lab.speech_online COMMAND cy_audio_lab_speech_test "${CMAKE_CURRENT_BINARY_DIR}")
    endif()
    if(CYAUDIOLAB_TEST_SPEECH_MODEL)
        add_test(NAME cy_audio_lab.speech_reproduction COMMAND "${CMAKE_COMMAND}"
            "-Dtester=$<TARGET_FILE:cy_audio_lab_reproduction_test>"
            "-Doutput_dir=${CMAKE_CURRENT_BINARY_DIR}/speech_reproduction"
            "-Dspeech_model=${CYAUDIOLAB_TEST_SPEECH_MODEL}"
            "-Dspeech_audio=${CYAUDIOLAB_TEST_SPEECH_AUDIO}"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/reproduction.cmake")
    endif()
endif()

add_library(cy_audio_lab_example_plugin MODULE ../examples/plugins/example_plugin.cpp)
target_include_directories(cy_audio_lab_example_plugin PRIVATE "${PROJECT_SOURCE_DIR}/include")
set_target_properties(cy_audio_lab_example_plugin PROPERTIES CXX_EXTENSIONS OFF PREFIX "")
add_executable(cy_audio_lab_plugin_test plugins.cpp)
target_link_libraries(cy_audio_lab_plugin_test PRIVATE CyAudioLab::Core)
set_target_properties(cy_audio_lab_plugin_test PROPERTIES CXX_EXTENSIONS OFF)
add_dependencies(cy_audio_lab_plugin_test cy_audio_lab_example_plugin)
if(MSVC)
    target_compile_options(cy_audio_lab_plugin_test PRIVATE /W4 /utf-8)
    target_compile_options(cy_audio_lab_example_plugin PRIVATE /W4 /utf-8)
endif()
add_test(NAME cy_audio_lab.plugins COMMAND cy_audio_lab_plugin_test "${CMAKE_CURRENT_BINARY_DIR}/plugins"
    "$<TARGET_FILE:cy_audio_lab_example_plugin>")

cmake_minimum_required(VERSION 3.23)
project(CyAudioLabConsumer LANGUAGES CXX)

find_package(CyAudioLab 0.1 CONFIG REQUIRED PATHS "${CyAudioLab_INSTALL_PREFIX}" NO_DEFAULT_PATH)
add_executable(cy_audio_lab_consumer main.cpp)
target_link_libraries(cy_audio_lab_consumer PRIVATE CyAudioLab::Core)
set_target_properties(cy_audio_lab_consumer PROPERTIES CXX_EXTENSIONS OFF)
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/consumer-$<CONFIG>.cmake"
    CONTENT "set(consumer_executable [==[$<TARGET_FILE:cy_audio_lab_consumer>]==])\n")

enable_testing()
add_test(NAME installed_api COMMAND cy_audio_lab_consumer)

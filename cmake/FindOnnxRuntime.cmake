if(TARGET OnnxRuntime::OnnxRuntime)
    set(OnnxRuntime_FOUND TRUE)
    return()
endif()

find_path(OnnxRuntime_INCLUDE_DIR NAMES onnxruntime_cxx_api.h
    HINTS "${OnnxRuntime_ROOT}/include" "${OnnxRuntime_ROOT}/build/native/include"
    PATH_SUFFIXES onnxruntime)
find_library(OnnxRuntime_LIBRARY NAMES onnxruntime HINTS "${OnnxRuntime_ROOT}/lib"
    "${OnnxRuntime_ROOT}/runtimes/win-x64/native")
include(FindPackageHandleStandardArgs)
find_package_handle_standard_args(OnnxRuntime REQUIRED_VARS OnnxRuntime_LIBRARY OnnxRuntime_INCLUDE_DIR)
if(OnnxRuntime_FOUND)
    add_library(OnnxRuntime::OnnxRuntime UNKNOWN IMPORTED GLOBAL)
    set_target_properties(OnnxRuntime::OnnxRuntime PROPERTIES
        IMPORTED_LOCATION "${OnnxRuntime_LIBRARY}"
        INTERFACE_INCLUDE_DIRECTORIES "${OnnxRuntime_INCLUDE_DIR}")
endif()

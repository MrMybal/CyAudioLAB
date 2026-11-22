if(TARGET FFmpeg::FFmpeg)
    set(FFmpeg_FOUND TRUE)
    return()
endif()

find_package(PkgConfig QUIET)
if(PkgConfig_FOUND AND NOT FFmpeg_ROOT)
    pkg_check_modules(FFMPEG QUIET IMPORTED_TARGET GLOBAL
        libavformat>=59 libavcodec>=59 libavutil>=57 libswresample>=4)
endif()

if(TARGET PkgConfig::FFMPEG)
    add_library(FFmpeg::FFmpeg ALIAS PkgConfig::FFMPEG)
    set(FFmpeg_FOUND TRUE)
else()
    find_path(FFmpeg_INCLUDE_DIR NAMES libavformat/avformat.h HINTS "${FFmpeg_ROOT}/include")
    find_library(FFmpeg_AVFORMAT_LIBRARY NAMES avformat HINTS "${FFmpeg_ROOT}/lib")
    find_library(FFmpeg_AVCODEC_LIBRARY NAMES avcodec HINTS "${FFmpeg_ROOT}/lib")
    find_library(FFmpeg_AVUTIL_LIBRARY NAMES avutil HINTS "${FFmpeg_ROOT}/lib")
    find_library(FFmpeg_SWRESAMPLE_LIBRARY NAMES swresample HINTS "${FFmpeg_ROOT}/lib")
    include(FindPackageHandleStandardArgs)
    find_package_handle_standard_args(FFmpeg REQUIRED_VARS FFmpeg_INCLUDE_DIR
        FFmpeg_AVFORMAT_LIBRARY FFmpeg_AVCODEC_LIBRARY FFmpeg_AVUTIL_LIBRARY FFmpeg_SWRESAMPLE_LIBRARY)
    if(FFmpeg_FOUND)
        add_library(FFmpeg::FFmpeg INTERFACE IMPORTED GLOBAL)
        set_target_properties(FFmpeg::FFmpeg PROPERTIES
            INTERFACE_INCLUDE_DIRECTORIES "${FFmpeg_INCLUDE_DIR}"
            INTERFACE_LINK_LIBRARIES "${FFmpeg_AVFORMAT_LIBRARY};${FFmpeg_AVCODEC_LIBRARY};${FFmpeg_AVUTIL_LIBRARY};${FFmpeg_SWRESAMPLE_LIBRARY}")
    endif()
endif()

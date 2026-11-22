file(MAKE_DIRECTORY "${output_dir}")

function(run_checked)
    execute_process(COMMAND ${ARGV} RESULT_VARIABLE status)
    if(NOT status STREQUAL "0")
        message(FATAL_ERROR "Discontinuity integration step failed (${status}): ${ARGV}")
    endif()
endfunction()

run_checked("${tester}" --prepare "${output_dir}")
file(STRINGS "${output_dir}/pause-seconds.txt" pause)

# Timestamp the resumed PCM frames against the same elapsed clock as the capture.
run_checked("${ffmpeg}" -hide_banner -loglevel error -y -i "${output_dir}/pause-pcm.wav"
    -af "asetnsamples=n=480:p=0,asetpts='PTS+if(gte(N,96000),${pause}/TB,0)'"
    -c:a pcm_s16le "${output_dir}/pause.mkv")
run_checked("${ffmpeg}" -hide_banner -loglevel error -y -i "${output_dir}/original.wav"
    -c:a aac -b:a 96k "${output_dir}/reencoded.m4a")
run_checked("${ffmpeg}" -hide_banner -loglevel error -y -i "${output_dir}/original.wav"
    -c:a libmp3lame -b:a 128k "${output_dir}/reencoded.mp3")
run_checked("${tester}" --check "${output_dir}")

string(RANDOM LENGTH 10 ALPHABET 0123456789abcdef suffix)
set(case_directory "${output_dir}/case-${suffix}")
file(MAKE_DIRECTORY "${case_directory}")
file(COPY "${output_dir}/pause.mkv" "${output_dir}/cut.wav" "${output_dir}/original.wav" DESTINATION "${case_directory}")
run_checked("${tester}" --record-case "${case_directory}")
file(COPY "${case_directory}" DESTINATION "${output_dir}/relocated")
run_checked("${tester}" --reopen-case "${output_dir}/relocated/case-${suffix}")

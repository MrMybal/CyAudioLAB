file(MAKE_DIRECTORY "${output_dir}")

function(run_checked)
    execute_process(COMMAND ${ARGV} RESULT_VARIABLE status)
    if(NOT status STREQUAL "0")
        message(FATAL_ERROR "Encoding integration step failed (${status}): ${ARGV}")
    endif()
endfunction()

run_checked("${tester}" --prepare "${output_dir}")

function(encode input output)
    run_checked("${ffmpeg}" -hide_banner -loglevel error -y -i "${output_dir}/${input}"
        ${ARGN} "${output_dir}/${output}")
endfunction()

encode(bwf-v2.wav bwf-rf64.wav -map_metadata -1 -c:a pcm_s16le -rf64 always -write_bext 1
    -metadata originator=CyAudioLab-RF64 -metadata time_reference=8589934677)
encode(bwf-v2.wav direct.mp3 -map_metadata -1 -c:a libmp3lame -b:a 192k)
encode(bwf-v2.wav filtered-once.mp3 -map_metadata -1 -c:a libmp3lame -b:a 192k -cutoff 15000)
encode(bwf-v2.wav before.mp3 -map_metadata -1 -c:a libmp3lame -b:a 96k)
encode(before.mp3 after.mp3 -map_metadata -1 -c:a libmp3lame -b:a 192k)
encode(before.mp3 same-rate.mp3 -map_metadata -1 -c:a libmp3lame -b:a 96k)
encode(before.mp3 retagged.mp3 -c:a copy -metadata title=Retagged)

run_checked("${tester}" --check "${output_dir}")

string(RANDOM LENGTH 10 ALPHABET 0123456789abcdef suffix)
set(case_directory "${output_dir}/case-${suffix}")
file(MAKE_DIRECTORY "${case_directory}")
foreach(source bwf-v2.wav bwf-rf64.wav before.mp3 after.mp3 direct.mp3 unparsed-tail.mp3 retagged.mp3)
    file(COPY "${output_dir}/${source}" DESTINATION "${case_directory}")
endforeach()
run_checked("${tester}" --record-case "${case_directory}")
file(COPY "${case_directory}" DESTINATION "${output_dir}/relocated")
run_checked("${tester}" --reopen-case "${output_dir}/relocated/case-${suffix}")

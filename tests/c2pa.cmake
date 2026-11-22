file(MAKE_DIRECTORY "${output_dir}")

function(run)
    execute_process(COMMAND ${ARGV} WORKING_DIRECTORY "${output_dir}"
        RESULT_VARIABLE result OUTPUT_VARIABLE output ERROR_VARIABLE error)
    if(NOT result STREQUAL "0")
        message(FATAL_ERROR "${ARGV} failed (${result})\n${output}\n${error}")
    endif()
endfunction()

run("${tester}" create)

file(WRITE "${output_dir}/cert.cnf" [=[
[req]
distinguished_name = subject
[subject]
[root]
basicConstraints = critical,CA:TRUE
keyUsage = critical,keyCertSign,cRLSign
subjectKeyIdentifier = hash
[leaf]
basicConstraints = critical,CA:FALSE
keyUsage = critical,digitalSignature
extendedKeyUsage = 1.3.6.1.5.5.7.3.36
subjectKeyIdentifier = hash
authorityKeyIdentifier = keyid:always
]=])
run("${openssl}" req -new -newkey ec -pkeyopt ec_paramgen_curve:prime256v1 -nodes -x509
    -config cert.cnf -extensions root -days 2 -subj "/CN=CyAudioLab Test Root/O=CyAudioLab Tests"
    -keyout root-key.pem -out root.pem)
run("${openssl}" req -new -newkey ec -pkeyopt ec_paramgen_curve:prime256v1 -nodes
    -config cert.cnf -subj "/CN=CyAudioLab Test Signer/O=CyAudioLab Tests" -keyout leaf-key.pem -out leaf.csr)
run("${openssl}" x509 -req -in leaf.csr -CA root.pem -CAkey root-key.pem -set_serial 2
    -extfile cert.cnf -extensions leaf -days 1 -out leaf.pem)
file(READ "${output_dir}/root.pem" root_pem)
file(READ "${output_dir}/leaf.pem" leaf_pem)
file(WRITE "${output_dir}/chain.pem" "${leaf_pem}${root_pem}")
file(WRITE "${output_dir}/manifest.json" [=[{
    "title": "CyAudioLab C2PA test WAV",
    "claim_generator_info": [{"name": "CyAudioLab tests"}],
    "alg": "es256",
    "private_key": "leaf-key.pem",
    "sign_cert": "chain.pem"
}]=])
file(WRITE "${output_dir}/settings.json" [=[{"verify":{"remote_manifest_fetch":false,"ocsp_fetch":false}}]=])
run("${c2patool}" unsigned.wav --settings settings.json -m manifest.json --create digitalCreation -o signed.wav --force)
run("${c2patool}" unsigned.wav --settings settings.json -m manifest.json --create digitalCreation -o detached.wav --sidecar --force)
file(WRITE "${output_dir}/malformed.c2pa" "invalid C2PA data")

run("${tester}" verify)

string(RANDOM LENGTH 10 ALPHABET 0123456789abcdef case_id)
run("${tester}" record-case "${case_id}")
file(COPY "${output_dir}/${case_id}" DESTINATION "${output_dir}/relocated")
run("${tester}" replay-case "relocated/${case_id}")

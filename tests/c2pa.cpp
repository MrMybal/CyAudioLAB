#include <cy_audio_lab/evidence.hpp>

#include <algorithm>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>

namespace {

using namespace cy::audio;
namespace fs = std::filesystem;

void check(bool condition, std::string_view message) {
    if (!condition) throw std::runtime_error(std::string(message));
}

void expect_status(const ProvenanceResult& result, ProvenanceStatus expected, std::string_view message) {
    if (result.status == expected) return;
    for (const auto& entry : result.diagnostics) std::cerr << entry << '\n';
    std::cerr << result.manifest_json << '\n';
    throw std::runtime_error(std::string(message));
}

template<class Function>
void fails_with(ErrorCode code, Function&& function) {
    try {
        function();
    } catch (const Error& error) {
        if (error.code() == code) return;
        throw;
    }
    throw std::runtime_error("Expected case C2PA error");
}

void write_unsigned_wave() {
    constexpr unsigned frames = 16000;
    std::ofstream out("unsigned.wav", std::ios::binary);
    const auto write_number = [&out](unsigned value, unsigned width) {
        for (unsigned i = 0; i < width; ++i) out.put(static_cast<char>((value >> (i * 8)) & 0xff));
    };
    out << "RIFF";
    write_number(36 + frames * 2, 4);
    out << "WAVEfmt ";
    write_number(16, 4);
    write_number(1, 2);
    write_number(1, 2);
    write_number(16000, 4);
    write_number(32000, 4);
    write_number(2, 2);
    write_number(16, 2);
    out << "data";
    write_number(frames * 2, 4);
    for (unsigned i = 0; i < frames; ++i) write_number((i % 40) * 400, 2);
    out.close();
    check(static_cast<bool>(out), "write PCM WAV fixture");
}

void flip_byte(const fs::path& target, std::streamoff position) {
    std::fstream file(target, std::ios::binary | std::ios::in | std::ios::out);
    const auto original = file.seekg(position).get();
    check(original != std::char_traits<char>::eof(), "read byte to modify");
    file.seekp(position).put(static_cast<char>(original ^ 1));
    file.close();
    check(static_cast<bool>(file), "change one byte without changing the file size");
}

void change_sample(const fs::path& source, const fs::path& target) {
    fs::copy_file(source, target, fs::copy_options::overwrite_existing);
    const auto wave = inspect_wave(target);
    const auto data = std::ranges::find(wave.chunks, "data", &RiffChunk::id);
    check(data != wave.chunks.end() && data->size > 2, "locate PCM chunk to modify");
    flip_byte(target, static_cast<std::streamoff>(data->data_offset + data->size / 2));
}

std::string read_test_roots() {
    std::ifstream roots("root.pem", std::ios::binary);
    check(static_cast<bool>(roots), "open test trust anchor");
    std::string pem{std::istreambuf_iterator<char>(roots), {}};
    check(!pem.empty(), "read test trust anchor");
    return pem;
}

void verify_fixtures() {
    check(c2pa_available(), "official SDK is available");
    const auto pem = read_test_roots();
    const C2paVerificationOptions trust{std::nullopt, pem};

    const auto untrusted = inspect_provenance("signed.wav");
    expect_status(untrusted, ProvenanceStatus::valid_untrusted, "verify the signature without trusting the test root by default");
    check(std::ranges::find(untrusted.diagnostics, "signingCredential.untrusted") != untrusted.diagnostics.end(),
        "report that the signing credential is untrusted");
    const fs::path unicode_name(u8"sign\u00e9.WAV");
    fs::copy_file("signed.wav", unicode_name, fs::copy_options::overwrite_existing);
    const auto trusted = verify_c2pa(unicode_name, trust);
    expect_status(trusted, ProvenanceStatus::valid_trusted, "trust the manifest signer with its configured root");
    check(trusted.origin == ProvenanceOrigin::embedded && trusted.active_manifest && !trusted.provider_version.empty(),
        "record manifest label, origin and SDK version");
    check(trusted.signer && trusted.signer->common_name == "CyAudioLab Test Signer" &&
        trusted.signer->algorithm && trusted.signer->certificate_serial_number,
        "return the SDK signing certificate details");
    expect_status(inspect_provenance("signed.wav"), ProvenanceStatus::valid_untrusted,
        "keep the configured trust root local to its verification call");

    change_sample("signed.wav", "changed.wav");
    const auto tampered = verify_c2pa("changed.wav", trust);
    expect_status(tampered, ProvenanceStatus::invalid, "detect altered PCM with the embedded manifest intact");
    check(tampered.origin == ProvenanceOrigin::embedded && tampered.active_manifest == trusted.active_manifest &&
        std::ranges::find(tampered.diagnostics, "assertion.dataHash.mismatch") != tampered.diagnostics.end(),
        "report the asset hash mismatch for the original manifest");

    const auto missing = inspect_provenance("unsigned.wav");
    expect_status(missing, ProvenanceStatus::missing, "report an unsigned WAV");
    check(!missing.origin && !missing.active_manifest, "missing WAV has no manifest details");

    const C2paVerificationOptions sidecar{fs::path("detached.c2pa"), pem};
    const auto detached = verify_c2pa("detached.wav", sidecar);
    expect_status(detached, ProvenanceStatus::valid_trusted, "verify the detached manifest against its WAV");
    check(detached.origin == ProvenanceOrigin::sidecar && detached.active_manifest, "report the supplied sidecar source");
    change_sample("detached.wav", "changed-detached.wav");
    expect_status(verify_c2pa("changed-detached.wav", sidecar), ProvenanceStatus::invalid,
        "reject the detached manifest against a changed WAV");
    expect_status(verify_c2pa("signed.wav", {fs::path("malformed.c2pa"), pem}), ProvenanceStatus::invalid,
        "reject a malformed explicitly supplied manifest even if the WAV has a valid embedded manifest");
}

void record_case(const fs::path& directory) {
    const auto sidecar = fs::path("manifests") / "detached.c2pa";
    fs::create_directories(directory / sidecar.parent_path());
    fs::copy_file("detached.c2pa", directory / sidecar);

    CaseDocument document;
    document.title = "C2PA replay test";
    for (const auto* name : {"detached.wav", "signed.wav"}) {
        fs::copy_file(name, directory / name);
        auto source = register_source(directory / name);
        source.path = name;
        document.sources.push_back(std::move(source));
    }

    const auto pem = read_test_roots();
    const AnalysisSlice slice{document.sources[0].sha256, 0, {0, 128}, {}};
    document.analyses.push_back(record_case_analysis(document, directory, slice, "levels", StatsSettings{}));
    document.c2pa_verifications.push_back(record_case_c2pa(document, directory, document.sources[0].sha256,
        "detached", {sidecar, pem}));
    document.c2pa_verifications.push_back(record_case_c2pa(document, directory, document.sources[1].sha256,
        "embedded", {{}, pem}));

    const auto& detached = document.c2pa_verifications[0];
    check(detached.status == ProvenanceStatus::valid_trusted && detached.sidecar && detached.sidecar->relative_path == sidecar &&
        detached.sidecar->sha256 == sha256("detached.c2pa"), "capture the SHA-256 of the exact detached manifest");
    const auto& embedded = document.c2pa_verifications[1];
    check(embedded.status == ProvenanceStatus::valid_trusted && !embedded.sidecar && embedded.origin == ProvenanceOrigin::embedded,
        "capture the embedded manifest verification");
    save_case(directory / "case.json", document);
    fails_with(ErrorCode::integrity, [&] { save_case(directory / sidecar, document); });
}

void reopen_case(const fs::path& directory) {
    const auto document = load_case(directory / "case.json");
    const auto full = replay_case(document, directory);
    check(full.matches_recorded && full.files.size() == 3 && full.analyses.size() == 3,
        "Verify both sources and the C2PA sidecar and replay embedded and detached records in a full case");
    check(document.c2pa_verifications.size() == 2, "reopen both verification records");
    check(replay_case_analysis(document, directory, "levels").matches_recorded,
        "keep signal measurements replayable in the same case");
    const auto& detached = document.c2pa_verifications[0];
    check(detached.signer && detached.signer->common_name == "CyAudioLab Test Signer" && detached.sidecar &&
        detached.status == ProvenanceStatus::valid_trusted && !detached.sdk_version.empty(), "restore the C2PA evidence and SDK version");
    const auto json = serialize_case(document);
    check(json.find("\"schema_version\": 3") != std::string::npos && serialize_case(parse_case(json)) == json,
        "round-trip schema v3 with C2PA data");
    const auto html = render_html_report(document);
    check(html.find("CyAudioLab Test Signer") != std::string::npos && html.find("valid_trusted") != std::string::npos &&
        html.find(detached.sidecar->sha256) != std::string::npos, "show status, signer and sidecar SHA-256 in HTML");

    for (const auto& record : document.c2pa_verifications) {
        const auto replayed = replay_case_c2pa(document, directory, record.id);
        check(replayed.matches_recorded && replayed.verification.status == ProvenanceStatus::valid_trusted &&
            replayed.verification.signer == record.signer && replayed.verification.provider_version == record.sdk_version,
            "recompute the C2PA verification in the relocated case");
    }

    auto changed = document;
    changed.c2pa_verifications.front().trusted_roots_pem.clear();
    const auto without_root = replay_case_c2pa(changed, directory, "detached");
    check(!without_root.matches_recorded && without_root.verification.status == ProvenanceStatus::valid_untrusted,
        "report a different result when replay uses a different trust policy");

    changed = document;
    changed.c2pa_verifications.front().signer->common_name = "Different signer";
    check(!replay_case_c2pa(changed, directory, "detached").matches_recorded,
        "detect a mismatch in recorded signer metadata");

    const auto manifest = directory / detached.sidecar->relative_path;
    flip_byte(manifest, 0);
    const auto with_changed_sidecar = replay_case(document, directory);
    const auto sidecar_check = std::ranges::find(with_changed_sidecar.files, CaseFileKind::c2pa_sidecar, &CaseFileVerification::kind);
    const auto detached_replay = std::ranges::find(with_changed_sidecar.analyses, "detached", &CaseAnalysisReplay::id);
    const auto embedded_replay = std::ranges::find(with_changed_sidecar.analyses, "embedded", &CaseAnalysisReplay::id);
    check(!with_changed_sidecar.matches_recorded && sidecar_check != with_changed_sidecar.files.end() &&
        sidecar_check->status == CaseFileStatus::mismatch && detached_replay != with_changed_sidecar.analyses.end() &&
        detached_replay->status == CaseReplayStatus::blocked && embedded_replay != with_changed_sidecar.analyses.end() &&
        embedded_replay->status == CaseReplayStatus::matched, "Block only the verification that requires the altered sidecar");
    fails_with(ErrorCode::integrity, [&] { static_cast<void>(replay_case_c2pa(document, directory, "detached")); });
    flip_byte(manifest, 0);
    const auto asset = directory / document.sources[0].path;
    const auto wave = inspect_wave(asset);
    const auto data = std::ranges::find(wave.chunks, "data", &RiffChunk::id);
    check(data != wave.chunks.end() && data->size > 0, "locate the relocated audio data chunk");
    flip_byte(asset, static_cast<std::streamoff>(data->data_offset));
    fails_with(ErrorCode::integrity, [&] { static_cast<void>(replay_case_c2pa(document, directory, "detached")); });
}

} // namespace

int main(int argc, char** argv) {
    try {
        check(argc >= 2, "provide the C2PA test operation");
        const std::string_view operation(argv[1]);
        if (operation == "create") write_unsigned_wave();
        else if (operation == "verify") verify_fixtures();
        else if (operation == "record-case" && argc == 3) record_case(argv[2]);
        else if (operation == "replay-case" && argc == 3) reopen_case(argv[2]);
        else throw std::runtime_error("Unknown C2PA test operation");
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
    return 0;
}

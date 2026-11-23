#pragma once

#include <cy_audio_lab/analysis.hpp>

#include <map>
#include <memory>
#include <variant>

namespace cy::audio {

// Plugin interface of the engine. Built-in tools and external libraries implement the same contract:
// a descriptor that declares the parameters and inputs, then a deterministic analysis or processing call.
// Analyses are recorded in a case and replayed; processing serves listening aids and recorded exports.

inline constexpr std::uint32_t plugin_api_version = 1;

enum class PluginKind { analyzer, processor };

// What an analyzer reads from the active track.
enum class PluginScope {
    selection,   // The selected frame range, or the whole track.
    whole_track, // The complete decoded track, whatever the selection.
    file         // The source file itself (container structure). No audio is decoded.
};

enum class ParameterKind { number, integer, boolean, choice };

struct PluginChoice {
    std::string id;    // Stable value saved in cases.
    std::string label; // English, translated when drawn.
};

struct PluginParameter {
    std::string id;
    std::string label;
    std::string unit;
    std::string help;
    ParameterKind kind{ParameterKind::number};
    double minimum{};
    double maximum{1};
    double default_number{};   // number, integer, boolean (0 or 1).
    std::vector<PluginChoice> choices;
    std::string default_choice;
};

using PluginValue = std::variant<double, bool, std::string>;

// Complete parameter set: every declared parameter, with its declared type.
struct PluginParameters {
    std::map<std::string, PluginValue> values;

    [[nodiscard]] double number(std::string_view id) const;
    [[nodiscard]] bool flag(std::string_view id) const;
    [[nodiscard]] const std::string& choice(std::string_view id) const;
    bool operator==(const PluginParameters&) const = default;
};

// An additional audio input.
enum class PluginReferenceKind {
    none,
    recording,   // Another registered recording: a reference to compare with or to cancel.
    noise_sample // A range of the same track that contains only the background noise.
};

struct PluginDescriptor {
    std::string id;      // Stable identifier, for example "cy.dehum". Saved in cases.
    std::string version; // Algorithm version. A different version cannot replay a recorded result.
    PluginKind kind{PluginKind::analyzer};
    std::string label;   // English, translated when drawn.
    std::string category;
    std::string summary;
    std::string icon;    // cyui icon glyph (UTF-8), optional.
    std::string publisher;
    PluginScope scope{PluginScope::selection};
    bool multichannel{};  // Receives every channel instead of the selected channel or mix.
    bool uses_band{};     // Accepts the selected frequency band.
    bool requires_band{};
    bool uses_regions{};  // Accepts time-frequency regions drawn on the spectrogram.
    bool requires_regions{};
    PluginReferenceKind reference{PluginReferenceKind::none};
    bool requires_reference{};
    std::string reference_label;
    std::vector<PluginParameter> parameters;
};

struct TimeFrequencyRegion {
    FrameRange frames;   // Absolute frames of the track.
    FrequencyBand band;
    bool operator==(const TimeFrequencyRegion& other) const {
        return frames.begin == other.frames.begin && frames.end == other.frames.end
            && band.low_hz == other.band.low_hz && band.high_hz == other.band.high_hz;
    }
};

struct PluginAudio {
    AudioView audio;               // Interleaved. Mono unless the plugin is multichannel.
    std::uint64_t first_frame{};   // Track frame of the first sample.
    int source_channels{};         // Decoded channel count of the track.
};

struct PluginRequest {
    PluginAudio input;
    std::optional<PluginAudio> reference;
    std::filesystem::path file;    // Source file, for file-scope analyzers.
    std::optional<FrequencyBand> band;
    std::vector<TimeFrequencyRegion> regions;
    PluginParameters parameters;   // Complete and validated.
};

// Cooperative cancellation and progress. Plugins call cancelled() regularly in long loops.
class PluginContext {
public:
    virtual ~PluginContext() = default;
    [[nodiscard]] virtual bool cancelled() const { return false; }
    virtual void progress(double /*fraction*/) {}
    // Throws Error(cancelled) when cancellation was requested.
    void check() const;
};

enum class EventSeverity { info, notice, warning };

struct PluginMetric {
    std::string id;
    std::string label;
    std::string unit;
    double value{};
    double tolerance{}; // Replay tolerance; 0 selects the default relative tolerance.
    bool operator==(const PluginMetric&) const = default;
};

struct PluginEvent {
    std::string kind;   // Short stable identifier, for example "repeat".
    std::string label;  // English description.
    FrameRange frames;  // Absolute track frames.
    std::optional<FrequencyBand> band;
    std::optional<FrameRange> related; // For example the original passage of a repetition.
    double score{};
    EventSeverity severity{EventSeverity::notice};
    std::string detail;
    bool operator==(const PluginEvent& other) const {
        const auto same = [](const FrameRange& a, const FrameRange& b) { return a.begin == b.begin && a.end == b.end; };
        const auto same_band = [](const std::optional<FrequencyBand>& a, const std::optional<FrequencyBand>& b) {
            return a.has_value() == b.has_value() && (!a || (a->low_hz == b->low_hz && a->high_hz == b->high_hz));
        };
        return kind == other.kind && label == other.label && same(frames, other.frames) && same_band(band, other.band)
            && related.has_value() == other.related.has_value() && (!related || same(*related, *other.related))
            && score == other.score && severity == other.severity && detail == other.detail;
    }
};

enum class SeriesDisplay {
    line,  // y against x.
    bars,
    track  // x in track seconds, y in Hz: drawn over the spectrogram.
};

struct PluginSeries {
    std::string id;
    std::string label;
    std::string x_unit;
    std::string y_unit;
    SeriesDisplay display{SeriesDisplay::line};
    std::vector<double> x;
    std::vector<double> y; // NaN marks a gap.
    double tolerance{};    // Replay tolerance on y; 0 selects the default relative tolerance.
    bool operator==(const PluginSeries&) const = default;
};

struct PluginTable {
    std::string id;
    std::string label;
    std::vector<std::string> columns;
    std::vector<std::vector<std::string>> rows;
    bool operator==(const PluginTable&) const = default;
};

struct PluginResult {
    std::string summary;               // One sentence in English.
    std::vector<PluginMetric> metrics;
    std::vector<PluginEvent> events;
    std::vector<PluginSeries> series;
    std::vector<PluginTable> tables;
    std::vector<std::string> notes;    // Interpretation limits.
    std::uint64_t event_frame_tolerance{}; // Replay tolerance on event boundaries.
    bool operator==(const PluginResult&) const = default;
};

class CYAUDIOLAB_API Plugin {
public:
    virtual ~Plugin() = default;
    [[nodiscard]] virtual const PluginDescriptor& descriptor() const noexcept = 0;
    // Analyzers. Deterministic for identical inputs and parameters. Event frames are absolute.
    [[nodiscard]] virtual PluginResult analyze(const PluginRequest& request, PluginContext& context) const;
    // Processors. Returns mono audio with the same frame count and sample rate as the input.
    [[nodiscard]] virtual AudioBuffer process(const PluginRequest& request, PluginContext& context) const;
};

struct PluginOrigin {
    bool builtin{true};
    std::filesystem::path library; // External plugins only.
    std::string sha256;            // Of the library file, for external plugins.
};

struct PluginEntry {
    std::shared_ptr<const Plugin> plugin;
    PluginOrigin origin;
};

struct PluginLoadProblem {
    std::filesystem::path library;
    std::string message;
};

// Thread-safe for concurrent lookups once populated. Populate before starting work.
class CYAUDIOLAB_API PluginRegistry {
public:
    PluginRegistry();
    // Throws Error(invalid_argument) for an invalid descriptor or a duplicate identifier.
    void add(std::shared_ptr<const Plugin> plugin, PluginOrigin origin = {});
    [[nodiscard]] const PluginEntry* find(std::string_view id) const noexcept;
    [[nodiscard]] std::span<const PluginEntry> entries() const noexcept;
    // Loads one external library that exports cyal_plugin_entry (see plugin_abi.h). Throws on failure.
    void load_library(const std::filesystem::path& file);
    // Loads every shared library of a folder. Problems are returned, not thrown.
    std::vector<PluginLoadProblem> load_directory(const std::filesystem::path& directory);

private:
    struct State;
    std::shared_ptr<State> state_;
};

// Validates a descriptor: identifiers, ranges, defaults and choices.
CYAUDIOLAB_API void validate_descriptor(const PluginDescriptor& descriptor);
// Fills defaults and checks every value. Unknown identifiers, wrong types and out-of-range values throw.
[[nodiscard]] CYAUDIOLAB_API PluginParameters resolve_parameters(const PluginDescriptor& descriptor,
    const PluginParameters& given = {});

// A plugin call with its inputs, before the audio is read.
struct PluginReference {
    std::string source_sha256;
    int stream_index{};
    std::optional<FrameRange> frames; // Empty reads the whole track.
    ChannelSelection channel{ChannelMode::average};
    bool operator==(const PluginReference& other) const {
        return source_sha256 == other.source_sha256 && stream_index == other.stream_index
            && frames.has_value() == other.frames.has_value()
            && (!frames || (frames->begin == other.frames->begin && frames->end == other.frames->end))
            && channel.mode == other.channel.mode && channel.channel == other.channel.channel
            && channel.other_channel == other.channel.other_channel;
    }
};

struct PluginRun {
    std::string plugin_id;
    PluginParameters parameters;
    std::optional<FrequencyBand> band;
    std::vector<TimeFrequencyRegion> regions;
    std::optional<PluginReference> reference;
};

// Runs a processing chain on audio in memory, for listening. Every step receives the previous output.
// A multichannel step is allowed only first. reference_audio supplies the reference of each step, if any.
using ReferenceReader = std::function<std::optional<PluginAudio>(const PluginReference&)>;
[[nodiscard]] CYAUDIOLAB_API AudioBuffer apply_processing(const PluginRegistry& registry, const PluginAudio& input,
    std::span<const PluginRun> chain, PluginContext& context, const ReferenceReader& reference_audio = {});

} // namespace cy::audio

#include "../common.hpp"
#include "../plugins.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <map>
#include <optional>
#include <set>

namespace cy::audio::tools {
namespace {

constexpr std::size_t max_elements = 5000;
constexpr std::size_t max_rows = 1000;
constexpr int max_depth = 16;
constexpr std::size_t max_text = 200;

using Bytes = std::vector<std::uint8_t>;

struct LimitReached {};

// Bounded, cached random access to the file. Never reads past the file size.
class Reader {
public:
    explicit Reader(const std::filesystem::path& path) : file_(path, std::ios::binary) {
        if (!file_) fail(ErrorCode::io, "Cannot open the source file");
        file_.seekg(0, std::ios::end);
        const auto end = file_.tellg();
        if (end < 0) fail(ErrorCode::io, "Cannot read the size of the source file");
        size_ = static_cast<std::uint64_t>(end);
    }

    [[nodiscard]] std::uint64_t size() const { return size_; }

    // Up to count bytes at offset, fewer at the end of the file.
    Bytes read(std::uint64_t offset, std::size_t count) {
        Bytes result;
        if (offset >= size_) return result;
        count = static_cast<std::size_t>(std::min<std::uint64_t>(count, size_ - offset));
        if (count <= 65536) {
            if (offset < cache_offset_ || offset + count > cache_offset_ + cache_.size()) {
                cache_offset_ = offset;
                cache_ = direct(offset, static_cast<std::size_t>(std::min<std::uint64_t>(262144, size_ - offset)));
                if (cache_.size() < count) count = cache_.size();
            }
            const auto start = static_cast<std::size_t>(offset - cache_offset_);
            result.assign(cache_.begin() + static_cast<std::ptrdiff_t>(start),
                cache_.begin() + static_cast<std::ptrdiff_t>(start + count));
            return result;
        }
        return direct(offset, count);
    }

    // Exactly count bytes or false.
    bool exact(std::uint64_t offset, std::size_t count, Bytes& out) {
        out = read(offset, count);
        return out.size() == count;
    }

private:
    Bytes direct(std::uint64_t offset, std::size_t count) {
        Bytes result(count);
        file_.clear();
        file_.seekg(static_cast<std::streamoff>(offset));
        file_.read(reinterpret_cast<char*>(result.data()), static_cast<std::streamsize>(count));
        result.resize(static_cast<std::size_t>(std::max<std::streamsize>(file_.gcount(), 0)));
        return result;
    }

    std::ifstream file_;
    std::uint64_t size_{};
    Bytes cache_;
    std::uint64_t cache_offset_{};
};

std::uint32_t be16(const std::uint8_t* p) { return static_cast<std::uint32_t>(p[0]) << 8 | p[1]; }
std::uint32_t be24(const std::uint8_t* p) { return static_cast<std::uint32_t>(p[0]) << 16 | be16(p + 1); }
std::uint32_t be32(const std::uint8_t* p) { return static_cast<std::uint32_t>(p[0]) << 24 | be24(p + 1); }
std::uint64_t be64(const std::uint8_t* p) { return static_cast<std::uint64_t>(be32(p)) << 32 | be32(p + 4); }
std::uint32_t le16(const std::uint8_t* p) { return static_cast<std::uint32_t>(p[1]) << 8 | p[0]; }
std::uint32_t le32(const std::uint8_t* p) { return static_cast<std::uint32_t>(le16(p + 2)) << 16 | le16(p); }
std::uint64_t le64(const std::uint8_t* p) { return static_cast<std::uint64_t>(le32(p + 4)) << 32 | le32(p); }
std::uint32_t syncsafe(const std::uint8_t* p) {
    return static_cast<std::uint32_t>(p[0] & 0x7F) << 21 | static_cast<std::uint32_t>(p[1] & 0x7F) << 14
        | static_cast<std::uint32_t>(p[2] & 0x7F) << 7 | (p[3] & 0x7F);
}

bool printable_id(const std::uint8_t* p, std::size_t count = 4) {
    for (std::size_t i = 0; i < count; ++i) {
        if (p[i] < 0x20 || p[i] > 0x7E) return false;
    }
    return true;
}

std::string fourcc(const std::uint8_t* p) {
    std::string result;
    for (int i = 0; i < 4; ++i) {
        if (p[i] == 0xA9) {
            result += "\xC2\xA9";
        } else if (p[i] >= 0x20 && p[i] <= 0x7E) {
            result += static_cast<char>(p[i]);
        } else {
            result += '.';
        }
    }
    return result;
}

void append_utf8(std::string& out, std::uint32_t code) {
    if (code < 0x80) {
        out += static_cast<char>(code);
    } else if (code < 0x800) {
        out += static_cast<char>(0xC0 | (code >> 6));
        out += static_cast<char>(0x80 | (code & 0x3F));
    } else if (code < 0x10000) {
        out += static_cast<char>(0xE0 | (code >> 12));
        out += static_cast<char>(0x80 | ((code >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (code & 0x3F));
    } else {
        out += static_cast<char>(0xF0 | (code >> 18));
        out += static_cast<char>(0x80 | ((code >> 12) & 0x3F));
        out += static_cast<char>(0x80 | ((code >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (code & 0x3F));
    }
}

// Valid UTF-8 is kept; other bytes are read as Latin-1. Control characters become spaces, the result is trimmed
// and limited to max_text bytes.
std::string clean_text(const std::uint8_t* data, std::size_t count) {
    std::string out;
    std::size_t i = 0;
    while (i < count && out.size() < max_text) {
        const auto byte = data[i];
        std::size_t length = 0;
        std::uint32_t code = 0;
        if (byte < 0x80) {
            length = 1;
            code = byte;
        } else if ((byte & 0xE0) == 0xC0) {
            length = 2;
            code = byte & 0x1Fu;
        } else if ((byte & 0xF0) == 0xE0) {
            length = 3;
            code = byte & 0x0Fu;
        } else if ((byte & 0xF8) == 0xF0) {
            length = 4;
            code = byte & 0x07u;
        }
        bool valid = length > 0 && i + length <= count;
        for (std::size_t k = 1; valid && k < length; ++k) {
            if ((data[i + k] & 0xC0) != 0x80) {
                valid = false;
            } else {
                code = code << 6 | (data[i + k] & 0x3Fu);
            }
        }
        if (!valid) {
            code = byte;
            length = 1;
        }
        if (code == 0) {
            if (!out.empty() && out.back() != ' ') out += ' ';
        } else if (code < 0x20 || code == 0x7F) {
            if (!out.empty() && out.back() != ' ') out += ' ';
        } else {
            append_utf8(out, code);
        }
        i += length;
    }
    while (!out.empty() && out.back() == ' ') out.pop_back();
    const auto start = out.find_first_not_of(' ');
    return start == std::string::npos ? std::string() : out.substr(start);
}

std::string clean_text(const Bytes& data, std::size_t begin = 0, std::size_t count = std::string::npos) {
    if (begin >= data.size()) return {};
    count = std::min(count, data.size() - begin);
    return clean_text(data.data() + begin, count);
}

std::string utf16_text(const std::uint8_t* data, std::size_t count, bool big_endian) {
    if (count >= 2 && data[0] == 0xFF && data[1] == 0xFE) {
        big_endian = false;
        data += 2;
        count -= 2;
    } else if (count >= 2 && data[0] == 0xFE && data[1] == 0xFF) {
        big_endian = true;
        data += 2;
        count -= 2;
    }
    std::string out;
    for (std::size_t i = 0; i + 1 < count && out.size() < max_text; i += 2) {
        std::uint32_t unit = big_endian ? be16(data + i) : le16(data + i);
        if (unit >= 0xD800 && unit < 0xDC00 && i + 3 < count) {
            const auto low = big_endian ? be16(data + i + 2) : le16(data + i + 2);
            if (low >= 0xDC00 && low < 0xE000) {
                unit = 0x10000 + ((unit - 0xD800) << 10) + (low - 0xDC00);
                i += 2;
            }
        }
        if (unit == 0) {
            if (!out.empty() && out.back() != ' ') out += ' ';
        } else if (unit < 0x20) {
            out += ' ';
        } else {
            append_utf8(out, unit);
        }
    }
    while (!out.empty() && out.back() == ' ') out.pop_back();
    return out;
}

// ID3v2 text with its encoding byte.
std::string id3_text(std::uint8_t encoding, const std::uint8_t* data, std::size_t count) {
    if (encoding == 1) return utf16_text(data, count, false);
    if (encoding == 2) return utf16_text(data, count, true);
    if (encoding == 3) return clean_text(data, count);
    std::string out;
    for (std::size_t i = 0; i < count && out.size() < max_text; ++i) {
        if (data[i] == 0) {
            if (!out.empty() && out.back() != ' ') out += ' ';
        } else if (data[i] < 0x20) {
            out += ' ';
        } else {
            append_utf8(out, data[i]);
        }
    }
    while (!out.empty() && out.back() == ' ') out.pop_back();
    return out;
}

// Position after a null terminator (one or two bytes) in an ID3 frame, or count.
std::size_t skip_terminated(std::uint8_t encoding, const std::uint8_t* data, std::size_t count) {
    if (encoding == 1 || encoding == 2) {
        for (std::size_t i = 0; i + 1 < count; i += 2) {
            if (data[i] == 0 && data[i + 1] == 0) return i + 2;
        }
        return count;
    }
    for (std::size_t i = 0; i < count; ++i) {
        if (data[i] == 0) return i + 1;
    }
    return count;
}

std::string lower(std::string text) {
    for (auto& c : text) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return text;
}

std::string quote(const std::string& text) {
    return "'" + text + "'";
}

// Days since 1970-01-01 to a civil date (proleptic Gregorian).
std::string iso_utc(std::int64_t unix_seconds) {
    auto days = unix_seconds / 86400;
    auto rest = unix_seconds % 86400;
    if (rest < 0) {
        rest += 86400;
        --days;
    }
    days += 719468;
    const auto era = (days >= 0 ? days : days - 146096) / 146097;
    const auto doe = days - era * 146097;
    const auto yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    auto year = yoe + era * 400;
    const auto doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const auto mp = (5 * doy + 2) / 153;
    const auto day = doy - (153 * mp + 2) / 5 + 1;
    const auto month = mp < 10 ? mp + 3 : mp - 9;
    if (month <= 2) ++year;
    char text[64];
    std::snprintf(text, sizeof text, "%04lld-%02lld-%02lldT%02lld:%02lld:%02lldZ", static_cast<long long>(year),
        static_cast<long long>(month), static_cast<long long>(day), static_cast<long long>(rest / 3600),
        static_cast<long long>(rest / 60 % 60), static_cast<long long>(rest % 60));
    return text;
}

std::string mac_time(std::uint64_t value) {
    return iso_utc(static_cast<std::int64_t>(value) - 2082844800LL);
}

std::string hex(const Bytes& data, std::size_t count) {
    static constexpr char digits[] = "0123456789ABCDEF";
    std::string out;
    for (std::size_t i = 0; i < std::min(count, data.size()); ++i) {
        if (i) out += ' ';
        out += digits[data[i] >> 4];
        out += digits[data[i] & 15];
    }
    return out;
}

double extended80(const std::uint8_t* p) {
    const auto exponent = static_cast<int>(be16(p) & 0x7FFF);
    const auto mantissa = be64(p + 2);
    if (exponent == 0 && mantissa == 0) return 0;
    const auto value = std::ldexp(static_cast<double>(mantissa), exponent - 16383 - 63);
    return (p[0] & 0x80) ? -value : value;
}

class Parser {
public:
    Parser(Reader& reader, PluginContext& context) : reader_(reader), context_(context) {}

    PluginResult run() {
        PluginResult result;
        std::string format = "unknown";
        try {
            format = parse();
        } catch (const LimitReached&) {
            finding("Parsing stopped after " + std::to_string(max_elements) + " elements.");
        }
        const auto size = reader_.size();
        end_ = std::min(end_, size);
        const auto trailing = size - end_;
        if (trailing > 0) {
            const auto head = reader_.read(end_, 16);
            const bool zeros = std::all_of(head.begin(), head.end(), [](std::uint8_t b) { return b == 0; });
            finding("Trailing data after the last parsed structure: " + std::to_string(trailing) + " bytes at offset "
                + std::to_string(end_) + (zeros ? " (zero bytes)" : " (first bytes " + hex(head, 8) + ")")
                + ". Data appended after the end of the container is worth checking.");
        }
        result.metrics.push_back({"elements", "Elements", "", static_cast<double>(elements_), 0.5});
        result.metrics.push_back({"trailing_bytes", "Trailing bytes", "bytes", static_cast<double>(trailing), 0.5});
        result.metrics.push_back({"unknown_elements", "Unknown elements", "", static_cast<double>(unknown_), 0.5});
        PluginTable table{.id = "structure", .label = "File structure", .columns = {"Offset", "Size", "Path", "Notes"}};
        table.rows = std::move(rows_);
        result.tables.push_back(std::move(table));
        if (elements_ > max_rows) finding("Only the first " + std::to_string(max_rows) + " elements are listed in the table.");
        result.notes = std::move(notes_);
        result.notes.push_back("The structure is read from the file bytes only; metadata can be edited without leaving "
            "a trace, so findings are indications to corroborate.");
        result.summary = "File structure of a " + format + " file: " + std::to_string(elements_) + " elements, "
            + std::to_string(trailing) + " trailing bytes.";
        return result;
    }

private:
    // Element bookkeeping.
    void element(std::uint64_t offset, std::uint64_t size, const std::string& path, const std::string& note, bool known = true) {
        if (elements_ >= max_elements) throw LimitReached{};
        ++elements_;
        if (!known) ++unknown_;
        if (rows_.size() < max_rows) rows_.push_back({std::to_string(offset), std::to_string(size), path, note});
        if (elements_ % 256 == 0) context_.check();
    }

    void finding(const std::string& text) {
        if (seen_.insert(text).second && notes_.size() < 200) notes_.push_back(text);
    }

    void covered(std::uint64_t end) { end_ = std::max(end_, std::min(end, reader_.size())); }

    void software(const std::string& label, const std::string& text) {
        if (text.empty()) return;
        const auto low = lower(text);
        std::string meaning = "identifies the software or device that wrote the file";
        if (low.find("lavf") != std::string::npos || low.find("lavc") != std::string::npos
            || low.find("ffmpeg") != std::string::npos) {
            meaning = "the file was written by FFmpeg (libavformat/libavcodec)";
        } else if (low.find("lame") != std::string::npos) {
            meaning = "the audio was encoded with LAME";
        } else if (low.find("libflac") != std::string::npos) {
            meaning = "the audio was encoded with the reference FLAC library";
        } else if (low.find("xiph") != std::string::npos || low.find("libvorbis") != std::string::npos
            || low.find("libopus") != std::string::npos) {
            meaning = "the audio was encoded with a Xiph.org reference library";
        } else if (low.find("audacity") != std::string::npos || low.find("adobe") != std::string::npos
            || low.find("audition") != std::string::npos || low.find("reaper") != std::string::npos
            || low.find("sound forge") != std::string::npos || low.find("pro tools") != std::string::npos
            || low.find("logic") != std::string::npos || low.find("garageband") != std::string::npos
            || low.find("sox") != std::string::npos || low.find("izotope") != std::string::npos
            || low.find("wavelab") != std::string::npos || low.find("cubase") != std::string::npos) {
            meaning = "the file was written by audio editing software";
        }
        finding(label + " " + quote(text) + ": " + meaning + ".");
    }

    std::string parse() {
        Bytes head;
        reader_.exact(0, 12, head);
        if (head.size() >= 12 && (std::memcmp(head.data(), "RIFF", 4) == 0 || std::memcmp(head.data(), "RF64", 4) == 0
            || std::memcmp(head.data(), "BW64", 4) == 0)) {
            parse_riff(head);
            return std::memcmp(head.data() + 8, "WAVE", 4) == 0 ? "WAVE" : "RIFF";
        }
        if (head.size() >= 12 && std::memcmp(head.data(), "FORM", 4) == 0) {
            parse_aiff(head);
            return "AIFF";
        }
        if (head.size() >= 8 && is_mp4(head)) {
            parse_atoms(0, reader_.size(), "", 0);
            finish_mp4();
            return "MP4/QuickTime";
        }
        if (head.size() >= 4 && std::memcmp(head.data(), "OggS", 4) == 0) {
            parse_ogg();
            return "Ogg";
        }
        std::uint64_t offset = 0;
        // Leading ID3v2 tags (MP3, sometimes FLAC).
        for (int guard = 0; guard < 4; ++guard) {
            const auto next = parse_id3v2(offset, reader_.size(), "");
            if (next == offset) break;
            offset = next;
        }
        Bytes magic;
        if (reader_.exact(offset, 4, magic) && std::memcmp(magic.data(), "fLaC", 4) == 0) {
            parse_flac(offset);
            return "FLAC";
        }
        if (parse_mpeg(offset)) return "MPEG audio";
        if (offset > 0) {
            finding("ID3v2 tag followed by unrecognised data.");
            return "tagged";
        }
        reader_.exact(0, 16, magic);
        element(0, reader_.size(), "file", "unrecognised structure, first bytes " + hex(magic, 16), false);
        covered(reader_.size());
        finding("Unrecognised file structure: first bytes " + hex(magic, 16) + ".");
        return "unknown";
    }

    // ---------------------------------------------------------------- RIFF / WAVE
    void parse_riff(const Bytes& head) {
        const auto size = reader_.size();
        const auto kind = fourcc(head.data());
        const auto form = fourcc(head.data() + 8);
        const auto declared = static_cast<std::uint64_t>(le32(head.data() + 4));
        std::uint64_t riff_end = declared + 8;
        std::uint64_t data_size = 0;
        bool has_ds64 = false;
        if (kind != "RIFF") {
            Bytes ds64;
            if (reader_.exact(12, 36, ds64) && std::memcmp(ds64.data(), "ds64", 4) == 0) {
                has_ds64 = true;
                riff_end = le64(ds64.data() + 8) + 8;
                data_size = le64(ds64.data() + 16);
            } else if (declared == 0xFFFFFFFFu) {
                riff_end = size;
                finding(kind + " file without a ds64 chunk: sizes cannot be checked.");
            }
        }
        element(0, riff_end, kind + " " + form, "declared size " + std::to_string(riff_end) + " bytes");
        if (riff_end > size) {
            finding("The " + kind + " header declares " + std::to_string(riff_end) + " bytes but the file has "
                + std::to_string(size) + ": the file is truncated.");
        }
        covered(12);
        parse_riff_chunks(12, std::min(riff_end, size), kind + " " + form, 1, has_ds64 ? data_size : 0);
        // Chunks appended after the declared end.
        auto offset = end_;
        while (offset + 8 <= size) {
            Bytes header;
            if (!reader_.exact(offset, 8, header) || !printable_id(header.data())) break;
            const auto chunk_size = static_cast<std::uint64_t>(le32(header.data() + 4));
            if (offset + 8 + chunk_size > size) break;
            finding("Chunk " + quote(fourcc(header.data())) + " lies after the end declared by the " + kind
                + " header: it was probably appended later.");
            parse_riff_chunks(offset, offset + 8 + chunk_size + (chunk_size & 1), "(after " + kind + ")", 1, 0);
            if (end_ <= offset) break;
            offset = end_;
        }
    }

    void parse_riff_chunks(std::uint64_t begin, std::uint64_t end, const std::string& parent, int depth, std::uint64_t ds64_data) {
        if (depth > max_depth) {
            finding("Nesting deeper than " + std::to_string(max_depth) + " levels was not parsed.");
            return;
        }
        static const std::set<std::string> known{"fmt ", "data", "fact", "LIST", "bext", "iXML", "axml", "cue ", "smpl",
            "inst", "acid", "JUNK", "junk", "PAD ", "FLLR", "filr", "id3 ", "ID3 ", "PEAK", "ds64", "cart", "umid",
            "_PMX", "MD5 ", "levl", "plst", "labl", "note", "ltxt", "DISP", "minf", "elm1", "regn", "ResU", "LGWV",
            "afsp", "SyLp", "chna", "dbmd", "mext", "link", "list", "aXML", "Fake", "CDif", "ovwf", "qlty", "uuid", "DGDA",
            "omfi", "ITRX", "bxml", "sxml", "Cr8r", "PRMI", "LIST"};
        auto offset = begin;
        while (offset + 8 <= end) {
            Bytes header;
            if (!reader_.exact(offset, 12, header) && header.size() < 8) break;
            if (!printable_id(header.data())) {
                finding("Unreadable chunk header at offset " + std::to_string(offset) + " in " + parent + ".");
                element(offset, end - offset, parent + "/?", "unreadable data", false);
                covered(end);
                return;
            }
            const auto id = fourcc(header.data());
            std::uint64_t chunk_size = le32(header.data() + 4);
            if (id == "data" && chunk_size == 0xFFFFFFFFu && ds64_data) chunk_size = ds64_data;
            const auto path = parent + "/" + id;
            auto chunk_end = offset + 8 + chunk_size;
            std::string note;
            if (chunk_end > end) {
                note = "declares " + std::to_string(chunk_size) + " bytes, only " + std::to_string(end - offset - 8) + " present; ";
                finding("Chunk " + quote(id) + " at offset " + std::to_string(offset) + " extends past its container: "
                    "the file is truncated or the size is wrong.");
                chunk_end = end;
            }
            const auto payload = offset + 8;
            const auto length = chunk_end - payload;
            note += describe_riff_chunk(id, payload, length, path, depth);
            // Every INFO sub-chunk is a text field, whatever its identifier.
            const bool is_known = known.contains(id) || parent.find("LIST(INFO)") != std::string::npos;
            element(offset, chunk_end - offset, path, note, is_known);
            if (!is_known) finding("Unknown chunk " + quote(id) + " at offset " + std::to_string(offset) + ".");
            auto next = chunk_end + (chunk_size & 1);
            if (next > end) next = chunk_end;
            covered(next);
            if (id == "LIST" && length >= 4) parse_riff_chunks(payload + 4, chunk_end, path + "(" + list_type_ + ")", depth + 1, 0);
            if ((id == "id3 " || id == "ID3 ") && length >= 10) parse_id3v2(payload, chunk_end, path);
            offset = next;
        }
        if (offset < end && end - offset < 8) {
            element(offset, end - offset, parent + "/?", "bytes too short for a chunk header", false);
            covered(end);
        }
    }

    std::string describe_riff_chunk(const std::string& id, std::uint64_t payload, std::uint64_t length,
        const std::string& path, int depth) {
        static_cast<void>(depth);
        Bytes data;
        if (id == "fmt ") {
            if (!reader_.exact(payload, 16, data)) return "too short";
            format_tag_ = le16(data.data());
            byte_rate_ = le32(data.data() + 8);
            const auto channels = le16(data.data() + 2);
            const auto rate = le32(data.data() + 4);
            const auto bits = le16(data.data() + 14);
            std::string name = format_tag_ == 1 ? "PCM" : format_tag_ == 3 ? "IEEE float" : format_tag_ == 0xFFFE ? "extensible"
                : format_tag_ == 0x55 ? "MPEG Layer III" : format_tag_ == 6 ? "A-law" : format_tag_ == 7 ? "mu-law"
                : format_tag_ == 2 ? "MS ADPCM" : format_tag_ == 0x11 ? "IMA ADPCM" : "format " + std::to_string(format_tag_);
            if (format_tag_ == 0xFFFE && reader_.exact(payload, 26, data)) {
                const auto sub = le16(data.data() + 24);
                name += sub == 1 ? " (PCM)" : sub == 3 ? " (IEEE float)" : " (subformat " + std::to_string(sub) + ")";
            }
            if (format_tag_ != 1 && format_tag_ != 3 && format_tag_ != 0xFFFE) {
                finding("The WAVE data is not PCM (" + name + "): it was encoded or converted.");
            }
            return name + ", " + std::to_string(channels) + " ch, " + std::to_string(rate) + " Hz, " + std::to_string(bits) + " bit";
        }
        if (id == "data") {
            std::string note = "audio data, " + std::to_string(length) + " bytes";
            if (byte_rate_ > 0) note += ", " + format_number(static_cast<double>(length) / byte_rate_, 3) + " s";
            return note;
        }
        if (id == "fact" && reader_.exact(payload, 4, data)) return std::to_string(le32(data.data())) + " sample frames";
        if (id == "LIST") {
            if (!reader_.exact(payload, 4, data)) return "too short";
            list_type_ = fourcc(data.data());
            return "list " + quote(list_type_);
        }
        if (path.find("LIST(INFO)") != std::string::npos || path.find("LIST(adtl)") != std::string::npos) {
            data = reader_.read(payload, static_cast<std::size_t>(std::min<std::uint64_t>(length, 4096)));
            if (id == "labl" || id == "note" || id == "ltxt") {
                if (data.size() < 4) return "too short";
                return "cue " + std::to_string(le32(data.data())) + ": " + quote(clean_text(data, id == "ltxt" ? 20 : 4));
            }
            const auto text = clean_text(data);
            if (id == "ISFT") software("Software tag (ISFT)", text);
            if (id == "ICRD") finding("Creation date tag (ICRD) " + quote(text) + ".");
            if (id == "IENG" || id == "ITCH") finding("Engineer/technician tag (" + id + ") " + quote(text) + ".");
            return quote(text);
        }
        if (id == "bext") {
            data = reader_.read(payload, static_cast<std::size_t>(std::min<std::uint64_t>(length, 65536)));
            if (data.size() < 346) return "too short for a Broadcast Wave extension";
            const auto description = clean_text(data, 0, 256);
            const auto originator = clean_text(data, 256, 32);
            const auto reference = clean_text(data, 288, 32);
            const auto date = clean_text(data, 320, 10);
            const auto time = clean_text(data, 330, 8);
            const auto version = data.size() >= 348 ? le16(data.data() + 346) : 0u;
            std::string history = data.size() > 602 ? clean_text(data, 602) : std::string();
            if (!originator.empty()) software("BWF originator", originator);
            if (!date.empty() || !time.empty()) finding("BWF origination date " + quote(date + " " + time) + ".");
            if (!history.empty()) finding("BWF coding history " + quote(history) + ".");
            return "Broadcast Wave v" + std::to_string(version) + ", description " + quote(description) + ", originator "
                + quote(originator) + ", reference " + quote(reference) + ", " + date + " " + time
                + (history.empty() ? std::string() : ", coding history " + quote(history));
        }
        if (id == "iXML" || id == "axml" || id == "_PMX" || id == "aXML") return "XML metadata, " + std::to_string(length) + " bytes";
        if (id == "cue " && reader_.exact(payload, 4, data)) return std::to_string(le32(data.data())) + " cue points";
        if (id == "JUNK" || id == "junk" || id == "PAD " || id == "FLLR" || id == "filr") return "padding";
        if (id == "id3 " || id == "ID3 ") return "embedded ID3 tag";
        if (id == "ds64") return "64-bit sizes";
        if (id == "smpl") return "sampler information";
        if (id == "PEAK") return "peak envelope";
        return std::to_string(length) + " bytes";
    }

    // ---------------------------------------------------------------- AIFF
    void parse_aiff(const Bytes& head) {
        const auto size = reader_.size();
        const auto form = fourcc(head.data() + 8);
        const auto end = static_cast<std::uint64_t>(be32(head.data() + 4)) + 8;
        element(0, end, "FORM " + form, "declared size " + std::to_string(end) + " bytes");
        if (end > size) finding("The FORM header declares " + std::to_string(end) + " bytes but the file has " + std::to_string(size) + ".");
        covered(12);
        static const std::set<std::string> known{"COMM", "SSND", "NAME", "AUTH", "(c) ", "ANNO", "FVER", "MARK", "INST",
            "COMT", "APPL", "ID3 ", "id3 ", "CHAN", "MIDI", "AESD", "basc", "cate", "trns", "FLLR", "PAD ", "wave"};
        auto offset = std::uint64_t{12};
        const auto limit = std::min(end, size);
        while (offset + 8 <= limit) {
            Bytes header;
            reader_.exact(offset, 8, header);
            if (header.size() < 8 || !printable_id(header.data())) {
                finding("Unreadable chunk header at offset " + std::to_string(offset) + ".");
                element(offset, limit - offset, "FORM " + form + "/?", "unreadable data", false);
                covered(limit);
                break;
            }
            const auto id = fourcc(header.data());
            const auto chunk_size = static_cast<std::uint64_t>(be32(header.data() + 4));
            auto chunk_end = offset + 8 + chunk_size;
            std::string note;
            if (chunk_end > limit) {
                note = "truncated; ";
                finding("Chunk " + quote(id) + " at offset " + std::to_string(offset) + " extends past the end of the file.");
                chunk_end = limit;
            }
            const auto payload = offset + 8;
            const auto length = chunk_end - payload;
            Bytes data;
            if (id == "COMM" && reader_.exact(payload, 18, data)) {
                note += std::to_string(be16(data.data())) + " ch, " + std::to_string(be32(data.data() + 2)) + " frames, "
                    + std::to_string(be16(data.data() + 6)) + " bit, " + format_number(extended80(data.data() + 8), 0) + " Hz";
                if (form == "AIFC" && reader_.exact(payload, 22, data)) {
                    const auto compression = fourcc(data.data() + 18);
                    note += ", compression " + quote(compression);
                    if (compression != "NONE" && compression != "sowt" && compression != "twos" && compression != "fl32"
                        && compression != "fl64" && compression != "in24" && compression != "in32") {
                        finding("AIFF-C compression " + quote(compression) + ": the audio was encoded.");
                    }
                }
            } else if (id == "NAME" || id == "AUTH" || id == "(c) " || id == "ANNO") {
                const auto text = clean_text(reader_.read(payload, static_cast<std::size_t>(std::min<std::uint64_t>(length, 4096))));
                note += quote(text);
                if (id == "ANNO") software("Annotation (ANNO)", text);
            } else if (id == "APPL" && reader_.exact(payload, 4, data)) {
                note += "application " + quote(fourcc(data.data()));
                finding("Application chunk " + quote(fourcc(data.data())) + ": written by a specific application.");
            } else if (id == "SSND") {
                note += "sound data, " + std::to_string(length) + " bytes";
            } else if (id == "FVER") {
                note += "format version";
            } else {
                note += std::to_string(length) + " bytes";
            }
            element(offset, chunk_end - offset, "FORM " + form + "/" + id, note, known.contains(id));
            if (!known.contains(id)) finding("Unknown chunk " + quote(id) + " at offset " + std::to_string(offset) + ".");
            if ((id == "ID3 " || id == "id3 ") && length >= 10) parse_id3v2(payload, chunk_end, "FORM " + form + "/" + id);
            auto next = chunk_end + (chunk_size & 1);
            if (next > limit) next = chunk_end;
            covered(next);
            offset = next;
        }
    }

    // ---------------------------------------------------------------- MP4 / QuickTime
    static bool is_mp4(const Bytes& head) {
        static const std::set<std::string> top{"ftyp", "moov", "mdat", "free", "skip", "wide", "pnot", "uuid"};
        return top.contains(fourcc(head.data() + 4)) && be32(head.data()) != 0xFFFFFFFFu;
    }

    void parse_atoms(std::uint64_t begin, std::uint64_t end, const std::string& parent, int depth) {
        if (depth > max_depth) {
            finding("Atom nesting deeper than " + std::to_string(max_depth) + " levels was not parsed.");
            return;
        }
        static const std::set<std::string> containers{"moov", "trak", "mdia", "minf", "stbl", "udta", "edts", "dinf",
            "mvex", "moof", "traf", "tref", "sinf", "schi", "ilst", "meta"};
        static const std::set<std::string> known{"ftyp", "moov", "mdat", "free", "skip", "wide", "pnot", "uuid", "mvhd",
            "trak", "tkhd", "mdia", "mdhd", "hdlr", "minf", "smhd", "vmhd", "nmhd", "gmhd", "dinf", "dref", "stbl", "stsd",
            "stts", "stsc", "stsz", "stz2", "stco", "co64", "stss", "ctts", "sgpd", "sbgp", "udta", "meta", "ilst", "edts",
            "elst", "iods", "mvex", "trex", "mehd", "moof", "mfhd", "traf", "tfhd", "tfdt", "trun", "sidx", "mfra", "tfra",
            "mfro", "tref", "chap", "sinf", "schi", "frma", "schm", "keys", "data", "mean", "name", "chpl", "load", "tapt",
            "clef", "prof", "enof", "Xtra", "SDLN", "smta", "cprt", "kind", "elng", "colr", "pasp", "btrt", "esds", "loci",
            "titl", "dscp", "auth", "perf", "gnre", "yrrc", "albm", "rtng", "clsf", "kywd", "XMP_", "pitm", "iinf", "iloc",
            "free", "pdin", "styp", "emsg", "prft", "cslg", "sdtp", "subs", "saiz", "saio", "senc", "pssh", "chan", "AUDH"};
        auto offset = begin;
        while (offset + 8 <= end) {
            Bytes header;
            reader_.exact(offset, 16, header);
            if (header.size() < 8) break;
            std::uint64_t atom_size = be32(header.data());
            std::uint64_t header_size = 8;
            if (atom_size == 1) {
                if (header.size() < 16) break;
                atom_size = be64(header.data() + 8);
                header_size = 16;
            } else if (atom_size == 0) {
                atom_size = end - offset;
            }
            const auto type = fourcc(header.data() + 4);
            const auto path = parent.empty() ? type : parent + "/" + type;
            const bool in_ilst = parent.size() >= 4 && parent.compare(parent.size() - 4, 4, "ilst") == 0;
            const bool in_udta = parent.size() >= 4 && parent.compare(parent.size() - 4, 4, "udta") == 0;
            if (atom_size < header_size || (!in_ilst && !printable_id(header.data() + 4) && header[4] != 0xA9)) {
                finding("Invalid atom header at offset " + std::to_string(offset) + " in " + (parent.empty() ? "the file" : parent) + ".");
                element(offset, end - offset, path, "invalid atom header", false);
                covered(end);
                return;
            }
            auto atom_end = offset + atom_size;
            std::string note;
            if (atom_end > end) {
                note = "declares " + std::to_string(atom_size) + " bytes, beyond its parent; ";
                finding("Atom " + quote(type) + " at offset " + std::to_string(offset)
                    + " extends past its parent or the end of the file: the file is truncated or damaged.");
                atom_end = end;
            }
            const auto payload = offset + header_size;
            const auto length = atom_end - payload;
            if (in_ilst) {
                note += describe_item(type, payload, length);
                element(offset, atom_end - offset, path, note);
            } else {
                note += describe_atom(type, payload, length, parent, in_udta);
                const bool is_known = known.contains(type) || header[4] == 0xA9;
                element(offset, atom_end - offset, path, note, is_known);
                if (!is_known) finding("Unknown atom " + quote(type) + " at offset " + std::to_string(offset) + ".");
            }
            if (parent.empty()) {
                if (type == "moov") moov_seen_ = true;
                if (type == "mdat" && !moov_seen_) mdat_first_ = true;
                covered(atom_end);
            }
            if (containers.contains(type) && !in_ilst) {
                auto child = payload;
                if (type == "meta") {
                    Bytes probe;
                    // ISO meta has 4 bytes of version and flags; QuickTime meta does not.
                    if (reader_.exact(payload, 8, probe) && std::memcmp(probe.data() + 4, "hdlr", 4) != 0) child += 4;
                }
                parse_atoms(child, atom_end, path, depth + 1);
            }
            if (atom_end <= offset) break;
            offset = atom_end;
        }
    }

    std::string describe_atom(const std::string& type, std::uint64_t payload, std::uint64_t length, const std::string& parent,
        bool in_udta) {
        Bytes data;
        const auto read = [&](std::size_t count) {
            data = reader_.read(payload, static_cast<std::size_t>(std::min<std::uint64_t>(length, count)));
            return data.size();
        };
        if (type == "ftyp") {
            if (read(256) < 8) return "too short";
            std::string note = "major brand " + quote(fourcc(data.data())) + ", version " + std::to_string(be32(data.data() + 4));
            std::string brands;
            for (std::size_t i = 8; i + 4 <= data.size(); i += 4) brands += (brands.empty() ? "" : ", ") + fourcc(data.data() + i);
            if (!brands.empty()) note += ", compatible " + brands;
            finding("File type brand " + quote(fourcc(data.data())) + (brands.empty() ? std::string() : " (compatible " + brands + ")") + ".");
            return note;
        }
        if (type == "mvhd" || type == "tkhd" || type == "mdhd") {
            if (read(40) < 20) return "too short";
            const auto version = data[0];
            std::uint64_t created = 0;
            std::uint64_t modified = 0;
            std::uint64_t scale = 0;
            std::uint64_t duration = 0;
            if (version == 1 && data.size() >= 36) {
                created = be64(data.data() + 4);
                modified = be64(data.data() + 12);
                if (type != "tkhd") {
                    scale = be32(data.data() + 20);
                    duration = be64(data.data() + 24);
                }
            } else {
                created = be32(data.data() + 4);
                modified = be32(data.data() + 8);
                if (type != "tkhd") {
                    scale = be32(data.data() + 12);
                    duration = be32(data.data() + 16);
                }
            }
            std::string note = "created " + (created ? mac_time(created) : std::string("not set")) + ", modified "
                + (modified ? mac_time(modified) : std::string("not set"));
            if (scale > 0) note += ", duration " + format_number(static_cast<double>(duration) / static_cast<double>(scale), 3) + " s";
            if (type == "mvhd") {
                if (!created && !modified) {
                    finding("Creation and modification times are not set in mvhd (zero): common with FFmpeg and with tools "
                        "that rewrite the file.");
                } else if (created != modified) {
                    finding("Creation and modification times differ in mvhd (created " + mac_time(created) + ", modified "
                        + mac_time(modified) + "): the file may have been modified after its creation.");
                } else {
                    finding("Movie creation time (mvhd) " + mac_time(created) + ".");
                }
            }
            return note;
        }
        if (type == "hdlr") {
            if (read(512) < 24) return "too short";
            const auto handler = fourcc(data.data() + 8);
            std::string name;
            if (data.size() > 24) {
                const auto count = data.size() - 24;
                if (static_cast<std::size_t>(data[24]) == count - 1 && count > 1) {
                    name = clean_text(data, 25, count - 1);
                } else {
                    name = clean_text(data, 24, count);
                }
            }
            if (!name.empty()) handlers_.insert(name);
            return "handler " + quote(handler) + (name.empty() ? std::string() : ", name " + quote(name));
        }
        if (type == "stsd") {
            if (read(16) < 16) return "too short";
            return std::to_string(be32(data.data() + 4)) + " entries, first " + quote(fourcc(data.data() + 12));
        }
        if (type == "stsz") {
            if (read(12) < 12) return "too short";
            return std::to_string(be32(data.data() + 8)) + " samples";
        }
        if (type == "stco" || type == "co64" || type == "elst" || type == "stts" || type == "stsc") {
            if (read(8) < 8) return "too short";
            return std::to_string(be32(data.data() + 4)) + " entries";
        }
        if (type == "mdat") return "media data, " + std::to_string(length) + " bytes";
        if (type == "free" || type == "skip" || type == "wide") return "padding, " + std::to_string(length) + " bytes";
        if (type == "uuid") {
            if (read(16) < 16) return "too short";
            return "extension " + hex(data, 16);
        }
        if (in_udta && !type.empty() && static_cast<unsigned char>(type[0]) == 0xC2) {
            // QuickTime international text: 16-bit length and language, then the text.
            if (read(4096) < 4) return std::to_string(length) + " bytes";
            if (data.size() >= 8 && std::memcmp(data.data() + 4, "data", 4) == 0) return describe_item(type, payload, length);
            const auto count = std::min<std::size_t>(be16(data.data()), data.size() - 4);
            const auto text = clean_text(data, 4, count);
            if (type == "\xC2\xA9swr" || type == "\xC2\xA9too" || type == "\xC2\xA9""enc" || type == "\xC2\xA9mak"
                || type == "\xC2\xA9mod") {
                software("Encoder tag " + type, text);
            } else if (type == "\xC2\xA9""day") {
                finding("Date tag " + type + " " + quote(text) + ".");
            }
            return quote(text);
        }
        static_cast<void>(parent);
        return std::to_string(length) + " bytes";
    }

    // iTunes-style metadata item: one or more 'data' atoms, optionally 'mean' and 'name'.
    std::string describe_item(const std::string& type, std::uint64_t payload, std::uint64_t length) {
        const auto data = reader_.read(payload, static_cast<std::size_t>(std::min<std::uint64_t>(length, 65536)));
        std::string name;
        std::string value;
        std::size_t at = 0;
        int guard = 0;
        while (at + 8 <= data.size() && guard++ < 16) {
            const auto size = static_cast<std::size_t>(be32(data.data() + at));
            if (size < 8 || at + size > data.size()) break;
            const auto child = fourcc(data.data() + at + 4);
            if (child == "name" && size > 12) name = clean_text(data, at + 12, size - 12);
            if (child == "data" && size >= 16) {
                const auto kind = be24(data.data() + at + 9);
                const auto begin = at + 16;
                const auto count = size - 16;
                std::string text;
                if (kind == 1) {
                    text = clean_text(data, begin, count);
                } else if (kind == 2) {
                    text = utf16_text(data.data() + begin, count, true);
                } else if (kind == 21 || kind == 22 || kind == 0) {
                    if (count >= 1 && count <= 8 && kind != 0) {
                        std::uint64_t number = 0;
                        for (std::size_t i = 0; i < count; ++i) number = number << 8 | data[begin + i];
                        text = std::to_string(number);
                    } else if (count == 8 && (type == "trkn" || type == "disk")) {
                        text = std::to_string(be16(data.data() + begin + 2)) + "/" + std::to_string(be16(data.data() + begin + 4));
                    } else {
                        text = std::to_string(count) + " bytes";
                    }
                } else {
                    text = std::to_string(count) + " bytes (type " + std::to_string(kind) + ")";
                }
                value += (value.empty() ? "" : " / ") + text;
            }
            at += size;
        }
        const auto label = type == "----" && !name.empty() ? "----:" + name : type;
        if (type == "\xC2\xA9too" || type == "\xC2\xA9swr" || type == "\xC2\xA9""enc" || label == "----:Encoding Params"
            || label == "----:iTunNORM" || type == "tool") {
            if (label != "----:iTunNORM") software("Encoder tag " + label, value);
        } else if (type == "\xC2\xA9""day") {
            finding("Date tag " + label + " " + quote(value) + ".");
        }
        return label + " = " + quote(value);
    }

    // ---------------------------------------------------------------- FLAC
    void parse_flac(std::uint64_t start) {
        const auto size = reader_.size();
        element(start, 4, "fLaC", "FLAC stream marker");
        covered(start + 4);
        auto offset = start + 4;
        bool last = false;
        int blocks = 0;
        while (!last && offset + 4 <= size && blocks++ < 1024) {
            Bytes header;
            reader_.exact(offset, 4, header);
            last = (header[0] & 0x80) != 0;
            const auto type = static_cast<std::size_t>(header[0] & 0x7F);
            const auto length = static_cast<std::uint64_t>(be24(header.data() + 1));
            auto block_end = offset + 4 + length;
            std::string note;
            if (block_end > size) {
                note = "truncated; ";
                finding("FLAC metadata block at offset " + std::to_string(offset) + " extends past the end of the file.");
                block_end = size;
            }
            static const std::array<const char*, 7> names{"STREAMINFO", "PADDING", "APPLICATION", "SEEKTABLE",
                "VORBIS_COMMENT", "CUESHEET", "PICTURE"};
            const auto name = type < names.size() ? std::string(names[type]) : "type " + std::to_string(type);
            const auto payload = offset + 4;
            const auto data = reader_.read(payload, static_cast<std::size_t>(std::min<std::uint64_t>(block_end - payload, 262144)));
            if (type == 0 && data.size() >= 34) {
                const auto rate = be24(data.data() + 10) >> 4;
                const auto channels = ((data[12] >> 1) & 7) + 1;
                const auto bits = (((data[12] & 1) << 4) | (data[13] >> 4)) + 1;
                const auto total = (static_cast<std::uint64_t>(data[13] & 15) << 32) | be32(data.data() + 14);
                const bool md5_zero = std::all_of(data.begin() + 18, data.begin() + 34, [](std::uint8_t b) { return b == 0; });
                note += std::to_string(rate) + " Hz, " + std::to_string(channels) + " ch, " + std::to_string(bits) + " bit, "
                    + std::to_string(total) + " samples, MD5 " + (md5_zero ? "not set" : hex(Bytes(data.begin() + 18, data.begin() + 34), 16));
                if (md5_zero) finding("The FLAC STREAMINFO MD5 signature is not set: some encoders and editors leave it empty.");
            } else if (type == 4) {
                note += vorbis_comment(data, 0, "FLAC");
            } else if (type == 2 && data.size() >= 4) {
                note += "application " + quote(fourcc(data.data()));
            } else if (type == 3) {
                note += std::to_string(data.size() / 18) + " seek points";
            } else if (type == 6 && data.size() >= 8) {
                const auto mime_length = std::min<std::size_t>(be32(data.data() + 4), data.size() - 8);
                note += "picture " + quote(clean_text(data, 8, mime_length));
            } else {
                note += std::to_string(length) + " bytes";
            }
            element(offset, block_end - offset, "fLaC/" + name, note, type <= 6);
            if (type == 127) finding("Invalid FLAC metadata block type at offset " + std::to_string(offset) + ".");
            covered(block_end);
            if (block_end <= offset) break;
            offset = block_end;
        }
        const auto tail = end_tags_start();
        if (offset < tail) {
            Bytes sync;
            reader_.exact(offset, 2, sync);
            const bool valid = sync.size() == 2 && sync[0] == 0xFF && (sync[1] & 0xFE) == 0xF8;
            element(offset, tail - offset, "frames", valid ? "audio frames" : "no FLAC frame sync after the metadata", valid);
            if (!valid) finding("No FLAC frame sync after the metadata blocks: the audio data is damaged or not FLAC.");
            covered(tail);
        }
        parse_end_tags();
    }

    // Vorbis comment (little-endian). Returns a short note; findings are recorded.
    std::string vorbis_comment(const Bytes& data, std::size_t at, const std::string& owner) {
        if (at + 4 > data.size()) return "too short";
        const auto vendor_length = static_cast<std::size_t>(le32(data.data() + at));
        if (at + 4 + vendor_length > data.size()) return "vendor string truncated";
        const auto vendor = clean_text(data, at + 4, vendor_length);
        software(owner + " vendor string", vendor);
        at += 4 + vendor_length;
        std::string note = "vendor " + quote(vendor);
        if (at + 4 > data.size()) return note;
        const auto count = le32(data.data() + at);
        at += 4;
        note += ", " + std::to_string(count) + " comments";
        for (std::uint32_t i = 0; i < count && i < 64 && at + 4 <= data.size(); ++i) {
            const auto length = static_cast<std::size_t>(le32(data.data() + at));
            if (at + 4 + length > data.size()) break;
            const auto comment = clean_text(data, at + 4, length);
            at += 4 + length;
            note += "; " + comment;
            const auto key = lower(comment.substr(0, comment.find('=')));
            const auto value = comment.find('=') == std::string::npos ? std::string() : comment.substr(comment.find('=') + 1);
            if (key == "encoder" || key == "encoded_by" || key == "encoding" || key == "software") {
                software(owner + " comment " + comment.substr(0, comment.find('=')), value);
            } else if (key == "date" || key == "creation_time") {
                finding(owner + " comment " + quote(comment) + ".");
            }
        }
        if (note.size() > 400) note = note.substr(0, 400) + "...";
        return note;
    }

    // ---------------------------------------------------------------- Ogg
    struct Stream {
        std::uint64_t first_offset{};
        std::uint64_t pages{};
        std::uint32_t last_sequence{};
        std::int64_t last_granule{-1};
        std::uint64_t gaps{};
        std::string codec{"unknown"};
        std::uint32_t rate{};
        std::uint32_t preskip{};
        bool eos{};
        std::uint64_t order{};
    };

    static std::uint32_t ogg_crc(const Bytes& page) {
        static const auto table = [] {
            std::array<std::uint32_t, 256> values{};
            for (std::uint32_t i = 0; i < 256; ++i) {
                auto r = i << 24;
                for (int k = 0; k < 8; ++k) r = (r & 0x80000000u) ? (r << 1) ^ 0x04C11DB7u : r << 1;
                values[i] = r;
            }
            return values;
        }();
        std::uint32_t crc = 0;
        for (std::size_t i = 0; i < page.size(); ++i) {
            const auto byte = (i >= 22 && i < 26) ? std::uint8_t{0} : page[i];
            crc = (crc << 8) ^ table[((crc >> 24) ^ byte) & 0xFF];
        }
        return crc;
    }

    void parse_ogg() {
        const auto size = reader_.size();
        std::map<std::uint32_t, Stream> streams;
        std::uint64_t offset = 0;
        std::uint64_t pages = 0;
        std::uint64_t crc_errors = 0;
        std::uint64_t bos_after_data = 0;
        bool data_seen = false;
        std::uint64_t first_crc_error = 0;
        while (offset + 27 <= size) {
            if (++pages % 1024 == 0) {
                context_.check();
                context_.progress(static_cast<double>(offset) / static_cast<double>(size));
            }
            Bytes header;
            reader_.exact(offset, 27, header);
            if (std::memcmp(header.data(), "OggS", 4) != 0) {
                // Resynchronise on the next capture pattern.
                const auto found = find_pattern(offset + 1, "OggS");
                const auto stop = found ? *found : size;
                element(offset, stop - offset, "?", "data without an Ogg page header", false);
                finding(std::to_string(stop - offset) + " bytes of non-Ogg data at offset " + std::to_string(offset) + ".");
                if (!found) break;
                covered(stop);
                offset = stop;
                continue;
            }
            const auto segments = header[26];
            Bytes lacing;
            if (!reader_.exact(offset + 27, segments, lacing)) {
                finding("Truncated Ogg page at offset " + std::to_string(offset) + ".");
                break;
            }
            std::uint64_t body = 0;
            for (const auto value : lacing) body += value;
            const auto page_size = 27 + segments + body;
            if (offset + page_size > size) {
                element(offset, size - offset, "page", "truncated Ogg page", false);
                finding("Truncated Ogg page at offset " + std::to_string(offset) + ": the file is cut.");
                covered(size);
                break;
            }
            const auto flags = header[5];
            const auto granule = static_cast<std::int64_t>(le64(header.data() + 6));
            const auto serial = le32(header.data() + 14);
            const auto sequence = le32(header.data() + 18);
            const auto stored_crc = le32(header.data() + 22);
            Bytes page;
            reader_.exact(offset, static_cast<std::size_t>(page_size), page);
            if (ogg_crc(page) != stored_crc) {
                if (!crc_errors) first_crc_error = offset;
                ++crc_errors;
            }
            const auto body_start = static_cast<std::size_t>(27 + segments);
            const bool new_stream = !streams.contains(serial);
            auto& stream = streams[serial];
            if (new_stream) {
                stream.first_offset = offset;
                stream.order = streams.size();
                if (data_seen) ++bos_after_data;
                if (!(flags & 2)) finding("Ogg stream " + std::to_string(serial) + " starts without a beginning-of-stream page.");
                identify(stream, page, body_start);
                element(offset, page_size, "stream " + std::to_string(serial) + "/identification",
                    "codec " + stream.codec + (stream.rate ? ", " + std::to_string(stream.rate) + " Hz" : std::string()));
            } else {
                if (sequence != stream.last_sequence + 1) ++stream.gaps;
                if (stream.pages == 1 && !(flags & 1)) {
                    element(offset, page_size, "stream " + std::to_string(serial) + "/comment", ogg_comment(stream, page, body_start));
                }
                data_seen = true;
            }
            ++stream.pages;
            stream.last_sequence = sequence;
            if (granule >= 0) stream.last_granule = granule;
            if (flags & 4) stream.eos = true;
            covered(offset + page_size);
            offset += page_size;
        }
        for (const auto& [serial, stream] : streams) {
            std::string note = std::to_string(stream.pages) + " pages, codec " + stream.codec;
            if (stream.rate && stream.last_granule >= 0) {
                const auto samples = static_cast<double>(stream.last_granule) - (stream.codec == "Opus" ? stream.preskip : 0);
                const auto rate = stream.codec == "Opus" ? 48000.0 : static_cast<double>(stream.rate);
                note += ", duration " + format_number(samples / rate, 3) + " s";
            }
            if (!stream.eos) note += ", no end-of-stream page";
            element(stream.first_offset, 0, "stream " + std::to_string(serial), note);
            if (stream.gaps) {
                finding("Ogg stream " + std::to_string(serial) + " has " + std::to_string(stream.gaps)
                    + " page sequence gap(s): pages were removed or the stream was edited.");
            }
            if (!stream.eos) finding("Ogg stream " + std::to_string(serial) + " has no end-of-stream page: the file may be truncated.");
        }
        if (crc_errors) {
            finding(std::to_string(crc_errors) + " Ogg page(s) fail the CRC check (first at offset " + std::to_string(first_crc_error)
                + "): the data was altered or damaged.");
        }
        if (bos_after_data) {
            finding("Chained Ogg: " + std::to_string(streams.size()) + " logical streams follow one another, as when files are "
                "concatenated.");
        } else if (streams.size() > 1) {
            finding("Multiplexed Ogg with " + std::to_string(streams.size()) + " logical streams.");
        }
    }

    static void identify(Stream& stream, const Bytes& page, std::size_t at) {
        const auto has = [&](std::size_t offset, const char* text, std::size_t count) {
            return at + offset + count <= page.size() && std::memcmp(page.data() + at + offset, text, count) == 0;
        };
        if (has(0, "\x01vorbis", 7) && at + 16 <= page.size()) {
            stream.codec = "Vorbis";
            stream.rate = le32(page.data() + at + 12);
        } else if (has(0, "OpusHead", 8) && at + 16 <= page.size()) {
            stream.codec = "Opus";
            stream.preskip = le16(page.data() + at + 10);
            stream.rate = le32(page.data() + at + 12);
        } else if (has(0, "\x7F""FLAC", 5) && at + 30 <= page.size()) {
            stream.codec = "FLAC";
            stream.rate = be24(page.data() + at + 27) >> 4;
        } else if (has(0, "Speex   ", 8) && at + 40 <= page.size()) {
            stream.codec = "Speex";
            stream.rate = le32(page.data() + at + 36);
        } else if (has(0, "\x80theora", 7)) {
            stream.codec = "Theora";
        }
    }

    std::string ogg_comment(const Stream& stream, const Bytes& page, std::size_t at) {
        const auto has = [&](const char* text, std::size_t count) {
            return at + count <= page.size() && std::memcmp(page.data() + at, text, count) == 0;
        };
        if (stream.codec == "Vorbis" && has("\x03vorbis", 7)) return vorbis_comment(page, at + 7, "Ogg Vorbis");
        if (stream.codec == "Opus" && has("OpusTags", 8)) return vorbis_comment(page, at + 8, "Ogg Opus");
        if (stream.codec == "FLAC" && at + 4 <= page.size() && (page[at] & 0x7F) == 4) return vorbis_comment(page, at + 4, "Ogg FLAC");
        if (stream.codec == "Speex") return vorbis_comment(page, at, "Ogg Speex");
        return "second page";
    }

    std::optional<std::uint64_t> find_pattern(std::uint64_t from, const char* pattern) {
        const auto size = reader_.size();
        const auto length = std::strlen(pattern);
        for (auto offset = from; offset < size; offset += 65536 - length) {
            const auto block = reader_.read(offset, 65536);
            if (block.size() < length) break;
            for (std::size_t i = 0; i + length <= block.size(); ++i) {
                if (std::memcmp(block.data() + i, pattern, length) == 0) return offset + i;
            }
            context_.check();
        }
        return std::nullopt;
    }

    // ---------------------------------------------------------------- ID3v2
    // Parses a tag at offset within limit; returns the offset after it, or offset when there is none.
    std::uint64_t parse_id3v2(std::uint64_t offset, std::uint64_t limit, const std::string& parent) {
        Bytes header;
        if (!reader_.exact(offset, 10, header) || std::memcmp(header.data(), "ID3", 3) != 0 || header[3] < 2 || header[3] > 4
            || ((header[6] | header[7] | header[8] | header[9]) & 0x80) != 0) {
            return offset;
        }
        const auto major = header[3];
        const auto flags = header[5];
        const auto tag_size = static_cast<std::uint64_t>(syncsafe(header.data() + 6));
        auto end = offset + 10 + tag_size + ((major == 4 && (flags & 0x10)) ? 10 : 0);
        const auto base = parent.empty() ? std::string("ID3v2") : parent + "/ID3v2";
        std::string note = "ID3v2." + std::to_string(major) + ", " + std::to_string(tag_size) + " bytes";
        if (flags & 0x80) note += ", unsynchronised";
        if (end > limit) {
            note += ", truncated";
            finding("ID3v2 tag at offset " + std::to_string(offset) + " extends past its container.");
            end = limit;
        }
        element(offset, end - offset, base, note);
        covered(end);
        const auto data = reader_.read(offset + 10, static_cast<std::size_t>(std::min<std::uint64_t>(end - offset - 10, 16u << 20)));
        std::size_t at = 0;
        if ((flags & 0x40) && data.size() >= 4) {
            at = major == 4 ? syncsafe(data.data()) : be32(data.data()) + 4;
        }
        const std::size_t id_size = major == 2 ? 3 : 4;
        const std::size_t frame_header = major == 2 ? 6 : 10;
        while (at + frame_header <= data.size()) {
            if (data[at] == 0) break; // Padding.
            if (!printable_id(data.data() + at, id_size)) {
                finding("Invalid ID3v2 frame at offset " + std::to_string(offset + 10 + at) + ".");
                break;
            }
            const std::string id(reinterpret_cast<const char*>(data.data() + at), id_size);
            std::size_t frame_size = major == 2 ? be24(data.data() + at + 3)
                : major == 4 ? syncsafe(data.data() + at + 4) : be32(data.data() + at + 4);
            const auto frame_flags = major == 2 ? 0u : be16(data.data() + at + 8);
            const auto start = at + frame_header;
            if (start + frame_size > data.size()) {
                finding("ID3v2 frame " + quote(id) + " extends past the tag.");
                frame_size = data.size() - start;
            }
            std::string text;
            const bool readable = !(major == 3 && (frame_flags & 0x00C0)) && !(major == 4 && (frame_flags & 0x000C));
            const auto* frame = data.data() + start;
            if (readable && frame_size >= 1) {
                const auto encoding = frame[0];
                if (id[0] == 'T' && id != "TXXX" && id != "TXX") {
                    text = id3_text(encoding, frame + 1, frame_size - 1);
                } else if (id == "TXXX" || id == "TXX" || id == "WXXX" || id == "WXX") {
                    const auto split = 1 + skip_terminated(encoding, frame + 1, frame_size - 1);
                    text = id3_text(encoding, frame + 1, split - 1) + " = "
                        + (id[0] == 'W' ? clean_text(frame + split, frame_size - split) : id3_text(encoding, frame + split, frame_size - split));
                } else if ((id == "COMM" || id == "COM" || id == "USLT" || id == "ULT") && frame_size >= 4) {
                    const auto split = 4 + skip_terminated(encoding, frame + 4, frame_size - 4);
                    text = id3_text(encoding, frame + 4, split - 4) + ": " + id3_text(encoding, frame + split, frame_size - split);
                } else if (id[0] == 'W') {
                    text = clean_text(frame, frame_size);
                } else if (id == "PRIV" || id == "UFID" || id == "UFI") {
                    text = "owner " + quote(clean_text(frame, skip_terminated(0, frame, frame_size)));
                } else if (id == "APIC" || id == "PIC") {
                    text = "picture, " + std::to_string(frame_size) + " bytes";
                } else {
                    text = std::to_string(frame_size) + " bytes";
                }
            }
            element(offset + 10 + at, frame_header + frame_size, base + "/" + id, text);
            if (id == "TSSE" || id == "TENC" || id == "TSS" || id == "TEN") {
                software("ID3 " + id, text);
            } else if (id == "TDRC" || id == "TDEN" || id == "TDTG" || id == "TYER" || id == "TDAT" || id == "TIME"
                || id == "TYE" || id == "TDA" || id == "TIM" || id == "TDOR") {
                finding("ID3 date frame " + id + " " + quote(text) + ".");
            } else if ((id == "TXXX" || id == "TXX") && (lower(text).find("encod") != std::string::npos
                || lower(text).find("software") != std::string::npos)) {
                const auto split = text.find(" = ");
                software("ID3 " + id + " " + quote(text.substr(0, split)),
                    split == std::string::npos ? text : text.substr(split + 3));
            } else if (id == "PRIV") {
                finding("ID3 private frame " + text + ": usually written by a specific application.");
            }
            at = start + frame_size;
        }
        return end;
    }

    // ---------------------------------------------------------------- End-of-file tags
    // Offset where ID3v1, Lyrics3 and APE tags at the end of the file begin.
    std::uint64_t end_tags_start() {
        if (!tail_.has_value()) {
            auto end = reader_.size();
            Bytes data;
            if (end >= 128 && reader_.exact(end - 128, 3, data) && std::memcmp(data.data(), "TAG", 3) == 0) {
                id3v1_ = end - 128;
                end -= 128;
            }
            if (end >= 15 && reader_.exact(end - 9, 9, data) && std::memcmp(data.data(), "LYRICS200", 9) == 0
                && reader_.exact(end - 15, 6, data)) {
                const auto length = static_cast<std::uint64_t>(std::strtoull(std::string(data.begin(), data.end()).c_str(), nullptr, 10));
                if (length + 15 <= end) {
                    lyrics_ = std::pair{end - 15 - length, length + 15};
                    end -= length + 15;
                }
            }
            if (end >= 32 && reader_.exact(end - 32, 32, data) && std::memcmp(data.data(), "APETAGEX", 8) == 0) {
                const auto size = static_cast<std::uint64_t>(le32(data.data() + 12));
                const bool header = (le32(data.data() + 20) & 0x80000000u) != 0;
                const auto total = size + (header ? 32 : 0);
                if (total <= end && size >= 32) {
                    ape_ = std::pair{end - total, total};
                    end -= total;
                }
            }
            tail_ = end;
        }
        return *tail_;
    }

    void parse_end_tags() {
        end_tags_start();
        if (ape_) {
            const auto [offset, total] = *ape_;
            Bytes footer;
            reader_.exact(offset + total - 32, 32, footer);
            const auto version = le32(footer.data() + 8);
            const auto size = le32(footer.data() + 12);
            const auto count = le32(footer.data() + 16);
            element(offset, total, "APE", "APEv" + std::to_string(version / 1000) + " tag, " + std::to_string(count) + " items");
            const auto data = reader_.read(offset + total - size, static_cast<std::size_t>(std::min<std::uint64_t>(size - 32, 1u << 20)));
            std::size_t at = 0;
            for (std::uint32_t i = 0; i < count && i < 256 && at + 9 <= data.size(); ++i) {
                const auto length = static_cast<std::size_t>(le32(data.data() + at));
                const auto item_flags = le32(data.data() + at + 4);
                std::size_t key_end = at + 8;
                while (key_end < data.size() && data[key_end] != 0) ++key_end;
                if (key_end >= data.size() || key_end + 1 + length > data.size()) break;
                const auto key = clean_text(data, at + 8, key_end - at - 8);
                const auto value = (item_flags & 6) == 0 ? clean_text(data, key_end + 1, length) : std::to_string(length) + " bytes";
                element(offset + (total - size) + at, key_end + 1 + length - at, "APE/" + key, quote(value));
                const auto low = lower(key);
                if (low == "encoder" || low == "tool" || low == "encoded by" || low == "software") software("APE " + key, value);
                at = key_end + 1 + length;
            }
            covered(offset + total);
        }
        if (lyrics_) {
            element(lyrics_->first, lyrics_->second, "Lyrics3v2", "lyrics tag");
            covered(lyrics_->first + lyrics_->second);
        }
        if (id3v1_) {
            Bytes data;
            reader_.exact(*id3v1_, 128, data);
            const auto title = clean_text(data, 3, 30);
            const auto artist = clean_text(data, 33, 30);
            const auto year = clean_text(data, 93, 4);
            const auto comment = clean_text(data, 97, data[125] == 0 && data[126] != 0 ? 28 : 30);
            const bool v11 = data[125] == 0 && data[126] != 0;
            element(*id3v1_, 128, "ID3v1", std::string(v11 ? "ID3v1.1" : "ID3v1") + ", title " + quote(title) + ", artist "
                + quote(artist) + ", year " + quote(year) + ", comment " + quote(comment));
            covered(*id3v1_ + 128);
        }
    }

    // ---------------------------------------------------------------- MPEG audio
    struct FrameHeader {
        std::uint32_t length{};
        int version{};     // 1, 2 or 25 (MPEG 2.5); 0 for ADTS.
        int layer{};
        int bitrate{};     // kbit/s.
        int rate{};
        int mode{};
        bool adts{};
    };

    static std::optional<FrameHeader> frame_header(const std::uint8_t* p) {
        if (p[0] != 0xFF || (p[1] & 0xE0) != 0xE0) return std::nullopt;
        FrameHeader header;
        const auto version_bits = (p[1] >> 3) & 3;
        const auto layer_bits = (p[1] >> 1) & 3;
        if (layer_bits == 0) {
            // ADTS AAC: 12-bit sync and layer 0.
            if ((p[1] & 0xF0) != 0xF0) return std::nullopt;
            static constexpr std::array<int, 13> rates{96000, 88200, 64000, 48000, 44100, 32000, 24000, 22050, 16000,
                12000, 11025, 8000, 7350};
            const auto index = (p[2] >> 2) & 15;
            if (index >= rates.size()) return std::nullopt;
            header.adts = true;
            header.rate = rates[index];
            header.length = (static_cast<std::uint32_t>(p[3] & 3) << 11) | (static_cast<std::uint32_t>(p[4]) << 3) | (p[5] >> 5);
            header.mode = ((p[2] & 1) << 2) | (p[3] >> 6);
            if (header.length < 7) return std::nullopt;
            return header;
        }
        if (version_bits == 1) return std::nullopt;
        header.version = version_bits == 3 ? 1 : version_bits == 2 ? 2 : 25;
        header.layer = 4 - layer_bits;
        const auto bitrate_index = p[2] >> 4;
        const auto rate_index = (p[2] >> 2) & 3;
        if (bitrate_index == 0 || bitrate_index == 15 || rate_index == 3) return std::nullopt;
        static constexpr int v1[3][15] = {{0, 32, 64, 96, 128, 160, 192, 224, 256, 288, 320, 352, 384, 416, 448},
            {0, 32, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320, 384},
            {0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320}};
        static constexpr int v2[3][15] = {{0, 32, 48, 56, 64, 80, 96, 112, 128, 144, 160, 176, 192, 224, 256},
            {0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160},
            {0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160}};
        static constexpr int rates[3] = {44100, 48000, 32000};
        header.bitrate = header.version == 1 ? v1[header.layer - 1][bitrate_index] : v2[header.layer - 1][bitrate_index];
        header.rate = rates[rate_index] / (header.version == 1 ? 1 : header.version == 2 ? 2 : 4);
        header.mode = p[3] >> 6;
        const auto padding = (p[2] >> 1) & 1;
        if (header.layer == 1) {
            header.length = static_cast<std::uint32_t>((12 * header.bitrate * 1000 / header.rate + padding) * 4);
        } else {
            const auto factor = header.layer == 3 && header.version != 1 ? 72 : 144;
            header.length = static_cast<std::uint32_t>(factor * header.bitrate * 1000 / header.rate + padding);
        }
        if (header.length < 4) return std::nullopt;
        return header;
    }

    // Two consecutive valid frames starting at offset.
    std::optional<FrameHeader> confirmed(std::uint64_t offset, std::uint64_t limit) {
        Bytes data;
        if (!reader_.exact(offset, 6, data)) return std::nullopt;
        const auto first = frame_header(data.data());
        if (!first || offset + first->length > limit) return std::nullopt;
        if (offset + first->length == limit) return first;
        if (!reader_.exact(offset + first->length, 6, data)) return first;
        const auto second = frame_header(data.data());
        if (!second || second->adts != first->adts || second->rate != first->rate) return std::nullopt;
        return first;
    }

    std::optional<std::uint64_t> resync(std::uint64_t from, std::uint64_t limit, std::uint64_t window) {
        const auto stop = std::min(limit, from + window);
        for (auto offset = from; offset + 6 <= stop; ++offset) {
            Bytes data;
            reader_.exact(offset, 2, data);
            if (data.size() == 2 && data[0] == 0xFF && (data[1] & 0xE0) == 0xE0 && confirmed(offset, limit)) return offset;
            if ((offset - from) % 65536 == 0) context_.check();
        }
        return std::nullopt;
    }

    void xing(std::uint64_t offset, const FrameHeader& header, std::uint64_t& declared_frames) {
        Bytes data;
        reader_.exact(offset, std::min<std::size_t>(header.length, 512), data);
        const bool mono = header.mode == 3;
        const std::size_t side = header.version == 1 ? (mono ? 17 : 32) : (mono ? 9 : 17);
        const auto at = 4 + side;
        if (at + 8 <= data.size() && (std::memcmp(data.data() + at, "Xing", 4) == 0 || std::memcmp(data.data() + at, "Info", 4) == 0)) {
            const auto kind = fourcc(data.data() + at);
            const auto flags = be32(data.data() + at + 4);
            auto position = at + 8;
            std::string note = kind == "Xing" ? "Xing header (variable bit rate)" : "Info header (constant bit rate)";
            if ((flags & 1) && position + 4 <= data.size()) {
                declared_frames = be32(data.data() + position);
                note += ", " + std::to_string(declared_frames) + " frames";
                position += 4;
            }
            if ((flags & 2) && position + 4 <= data.size()) {
                note += ", " + std::to_string(be32(data.data() + position)) + " bytes";
                position += 4;
            }
            if (flags & 4) position += 100;
            if (flags & 8) position += 4;
            if (position + 9 <= data.size() && printable_id(data.data() + position, 4)) {
                const auto encoder = clean_text(data, position, 9);
                note += ", encoder " + quote(encoder);
                software("Encoder string in the " + kind + " header", encoder);
                if (encoder.rfind("LAME", 0) == 0 && position + 24 <= data.size()) {
                    const auto delay = be24(data.data() + position + 21);
                    note += ", delay " + std::to_string(delay >> 12) + ", padding " + std::to_string(delay & 0xFFF);
                }
            }
            element(offset + at, header.length - at, "frames/" + kind, note);
            return;
        }
        if (36 + 18 <= data.size() && std::memcmp(data.data() + 36, "VBRI", 4) == 0) {
            declared_frames = be32(data.data() + 36 + 14);
            element(offset + 36, header.length - 36, "frames/VBRI", "Fraunhofer VBRI header, " + std::to_string(declared_frames) + " frames");
            finding("VBRI header: the file was encoded with a Fraunhofer encoder.");
        }
    }

    bool parse_mpeg(std::uint64_t start) {
        const auto limit = end_tags_start();
        if (start >= limit) return false;
        // The first frame must be confirmed by the next one, within 4 KB of the start.
        const auto first = resync(start, limit, 4096);
        if (!first) return false;
        if (*first > start) {
            element(start, *first - start, "?", "data before the first frame", false);
            finding(std::to_string(*first - start) + " bytes of unidentified data before the first audio frame.");
        }
        std::uint64_t offset = *first;
        std::uint64_t frames = 0;
        std::uint64_t declared = 0;
        std::set<int> bitrates;
        std::set<int> rates;
        std::set<int> modes;
        std::uint64_t junk = 0;
        std::uint64_t junk_blocks = 0;
        std::optional<FrameHeader> format;
        auto run_start = offset;
        std::uint64_t run_frames = 0;
        const auto flush_run = [&] {
            if (run_frames == 0) return;
            std::string note = std::to_string(run_frames) + " frames";
            if (format) {
                note += format->adts ? ", AAC ADTS, " + std::to_string(format->rate) + " Hz"
                    : ", MPEG-" + std::string(format->version == 25 ? "2.5" : std::to_string(format->version)) + " Layer "
                        + std::string(format->layer == 3 ? "III" : format->layer == 2 ? "II" : "I") + ", "
                        + std::to_string(format->rate) + " Hz";
            }
            element(run_start, offset - run_start, "frames", note);
            run_frames = 0;
        };
        while (offset + 4 <= limit) {
            Bytes data;
            reader_.exact(offset, 6, data);
            const auto header = data.size() >= 6 ? frame_header(data.data()) : std::nullopt;
            if (!header || (format && (header->adts != format->adts || header->rate != format->rate))) {
                flush_run();
                const auto next = resync(offset + 1, limit, 65536);
                const auto stop = next ? *next : limit;
                junk += stop - offset;
                ++junk_blocks;
                element(offset, stop - offset, "?", next ? "data between audio frames" : "data after the last audio frame", false);
                if (!next) {
                    covered(stop);
                    break;
                }
                offset = stop;
                run_start = offset;
                continue;
            }
            if (!format) {
                format = header;
                if (!header->adts) xing(offset, *header, declared);
            }
            if (offset + header->length > limit) {
                flush_run();
                element(offset, limit - offset, "frames/last", "truncated last frame", false);
                finding("The last audio frame is truncated: the file was cut.");
                covered(limit);
                offset = limit;
                break;
            }
            ++frames;
            ++run_frames;
            bitrates.insert(header->bitrate);
            rates.insert(header->rate);
            modes.insert(header->mode);
            offset += header->length;
            covered(offset);
            if (frames % 4096 == 0) {
                context_.check();
                context_.progress(static_cast<double>(offset) / static_cast<double>(limit));
            }
        }
        flush_run();
        if (format && !format->adts) {
            finding(std::to_string(frames) + " MPEG audio frames, " + (bitrates.size() > 1 ? "variable" : "constant") + " bit rate"
                + (bitrates.size() == 1 ? " (" + std::to_string(*bitrates.begin()) + " kbit/s)" : std::string()) + ".");
            const auto expected = frames > 0 ? frames - 1 : 0;
            if (declared && (declared + 1 < expected || declared > expected + 1)) {
                finding("The encoder header declares " + std::to_string(declared) + " frames but " + std::to_string(frames)
                    + " were found: the file may have been cut, joined or edited after encoding.");
            }
        }
        if (modes.size() > 1) finding("The channel mode changes between frames: the stream may have been joined from several sources.");
        if (junk) {
            finding(std::to_string(junk) + " bytes of non-audio data in " + std::to_string(junk_blocks)
                + " place(s) between or after the audio frames.");
        }
        parse_end_tags();
        return true;
    }

    Reader& reader_;
    PluginContext& context_;
    std::vector<std::vector<std::string>> rows_;
    std::vector<std::string> notes_;
    std::set<std::string> seen_;
    std::set<std::string> handlers_;
    std::size_t elements_{};
    std::size_t unknown_{};
    std::uint64_t end_{};
    std::uint32_t format_tag_{};
    std::uint32_t byte_rate_{};
    std::string list_type_;
    bool moov_seen_{};
    bool mdat_first_{};
    std::optional<std::uint64_t> tail_;
    std::optional<std::uint64_t> id3v1_;
    std::optional<std::pair<std::uint64_t, std::uint64_t>> ape_;
    std::optional<std::pair<std::uint64_t, std::uint64_t>> lyrics_;

public:
    void finish_mp4() {
        if (!handlers_.empty()) {
            std::string names;
            for (const auto& name : handlers_) names += (names.empty() ? "" : ", ") + quote(name);
            finding("Handler names " + names + ": they often identify the muxing library or device.");
        }
        if (moov_seen_) {
            finding(mdat_first_ ? "The movie header (moov) follows the media data (mdat): written without fast start."
                                : "The movie header (moov) precedes the media data: fast-start layout.");
        }
    }
};

PluginDescriptor make_descriptor() {
    PluginDescriptor descriptor{.id = "cy.container", .version = "1.0.0", .kind = PluginKind::analyzer,
        .label = "File structure", .category = "Structure",
        .summary = "Lists the chunks, atoms, blocks and tags of the source file and highlights metadata worth checking."};
    descriptor.scope = PluginScope::file;
    return descriptor;
}

class Container final : public BasicPlugin {
public:
    Container() : BasicPlugin(make_descriptor()) {}

    [[nodiscard]] PluginResult analyze(const PluginRequest& request, PluginContext& context) const override {
        if (request.file.empty()) fail(ErrorCode::invalid_argument, "File structure needs the source file");
        Reader reader(request.file);
        Parser parser(reader, context);
        auto result = parser.run();
        context.progress(1.0);
        return result;
    }
};

} // namespace

std::shared_ptr<const Plugin> make_container() {
    return std::make_shared<Container>();
}

} // namespace cy::audio::tools

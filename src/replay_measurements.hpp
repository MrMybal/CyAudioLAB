#pragma once

#include <cy_audio_lab/evidence.hpp>

#include "operation_control.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <type_traits>

namespace cy::audio::detail {

using MeasurementDifferences = std::vector<ReplayMeasurementDifference>;

class MeasurementComparison {
    static constexpr double absolute_tolerance = 1e-12;
    static constexpr double relative_tolerance = 1e-9;

public:
    explicit MeasurementComparison(MeasurementDifferences* differences) : differences_(differences) {}

    [[nodiscard]] bool matches() const { return matches_; }

    template<class T>
    void exact(std::string_view field, const T& recorded, const T& recalculated) {
        if (recorded != recalculated) differ(field, recorded, recalculated, {});
    }

    void approximate(std::string_view field, double recorded, double recalculated,
        double absolute = absolute_tolerance, double relative = relative_tolerance) {
        const auto tolerance = limit(recorded, recalculated, absolute, relative);
        if (outside_limit(recorded, recalculated, tolerance)) differ(field, recorded, recalculated, tolerance);
    }

    void approximate(std::string_view field, std::optional<double> recorded, std::optional<double> recalculated,
        double absolute = absolute_tolerance, double relative = relative_tolerance) {
        if (recorded && recalculated) approximate(field, *recorded, *recalculated, absolute, relative);
        else exact(field, recorded, recalculated);
    }

    void section(std::string_view field, const auto& compare) {
        const auto previous = path_.size();
        if (differences_) append(field);
        compare();
        path_.resize(previous);
    }

    template<class T>
    void optional(std::string_view field, const std::optional<T>& recorded, const std::optional<T>& recalculated,
        const auto& compare) {
        section(field, [&] {
            exact("present", recorded.has_value(), recalculated.has_value());
            if (recorded && recalculated) compare(*this, *recorded, *recalculated);
        });
    }

    void sequence(std::string_view field, const auto& recorded, const auto& recalculated, const auto& compare) {
        section(field, [&] {
            exact("size", recorded.size(), recalculated.size());
            const auto length = std::min(recorded.size(), recalculated.size());
            for (std::size_t i = 0; i < length; ++i) {
                if (i % 16384 == 0) check_operation_cancelled();
                index(i, [&] { compare(*this, recorded[i], recalculated[i]); });
            }
        });
    }

    void numbers(std::string_view field, const auto& recorded, const auto& recalculated) {
        section(field, [&] {
            exact("size", recorded.size(), recalculated.size());
            const auto length = std::min(recorded.size(), recalculated.size());
            for (std::size_t i = 0; i < length; ++i) {
                if (i % 16384 == 0) check_operation_cancelled();
                const auto a = static_cast<double>(recorded[i]);
                const auto b = static_cast<double>(recalculated[i]);
                const auto tolerance = limit(a, b, absolute_tolerance, relative_tolerance);
                if (outside_limit(a, b, tolerance)) index(i, [&] { differ({}, a, b, tolerance); });
            }
        });
    }

private:
    [[nodiscard]] static double limit(double a, double b, double absolute, double relative) {
        return std::isfinite(a) && std::isfinite(b) ? absolute + relative * std::max(std::abs(a), std::abs(b)) : absolute;
    }

    [[nodiscard]] static bool outside_limit(double a, double b, double tolerance) {
        return !std::isfinite(a) || !std::isfinite(b) || std::abs(a - b) > tolerance;
    }

    void append(std::string_view field) {
        if (field.empty()) return;
        if (!path_.empty()) path_ += '.';
        path_ += field;
    }

    void index(std::size_t i, const auto& compare) {
        const auto previous = path_.size();
        if (differences_) {
            path_ += '[';
            char digits[32];
            const auto end = std::to_chars(digits, digits + sizeof(digits), i).ptr;
            path_.append(digits, end);
            path_ += ']';
        }
        compare();
        path_.resize(previous);
    }

    template<class T>
    void differ(std::string_view field, const T& recorded, const T& recalculated, std::optional<double> tolerance) {
        matches_ = false;
        if (!differences_) return;
        const auto previous = path_.size();
        append(field);
        differences_->push_back({path_, display(recorded), display(recalculated), tolerance});
        path_.resize(previous);
    }

    template<class T>
    static std::string display(const std::optional<T>& value) {
        return value ? display(*value) : "Absent";
    }

    template<class T>
    static std::string display(const T& value) {
        if constexpr (std::is_enum_v<T>) {
            return display(static_cast<std::underlying_type_t<T>>(value));
        } else if constexpr (std::is_same_v<T, bool>) {
            return value ? "true" : "false";
        } else if constexpr (std::is_same_v<T, char>) {
            return std::string(1, value);
        } else if constexpr (std::is_arithmetic_v<T>) {
            char text[64];
            const auto end = std::to_chars(text, text + sizeof(text), value).ptr;
            return {text, end};
        } else {
            return std::string(value);
        }
    }

    MeasurementDifferences* differences_;
    std::string path_;
    bool matches_{true};
};

} // namespace cy::audio::detail

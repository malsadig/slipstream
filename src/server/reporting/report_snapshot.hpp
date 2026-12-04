#pragma once

#include "slipstream/messages.hpp"

#include <array>
#include <cstdint>

namespace slipstream::server {
    struct ReportSnapshot {
        std::uint64_t ts_ns{};
        std::array<char, kSymbolSize> symbol{};
        std::uint64_t window_updates{};
        std::int64_t vwap_px{};
        bool has_vwap{};

        bool operator==(const ReportSnapshot&) const = default;
    };
}

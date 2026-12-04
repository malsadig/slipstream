#pragma once

#include <optional>
#include <cstdint>

namespace slipstream::server {
    struct PriceLevel {
        std::int64_t px{};
        std::uint32_t qty{};
    };

    // Latest best bid and ask only; no depth or individual orders.
    struct TopOfBook {
        std::uint64_t ts_ns{};
        std::optional<PriceLevel> bid;
        std::optional<PriceLevel> ask;
    };
}
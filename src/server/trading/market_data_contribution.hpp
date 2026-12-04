#pragma once

#include "slipstream/messages.hpp"

#include <cstdint>
#include <optional>

namespace slipstream::server {
    struct MarketDataContribution {
        std::uint64_t total_qty{};
        std::optional<std::int64_t> price;
    };

    [[nodiscard]] inline MarketDataContribution marketDataContribution(const MarketData& market_data) noexcept {
        const auto total_qty = static_cast<std::uint64_t>(market_data.bid_qty) + market_data.ask_qty;
        if (total_qty == 0) {
            return {0, std::nullopt};
        }

        __extension__ using Wide = __int128;
        const Wide numerator = static_cast<Wide>(market_data.bid_px) * market_data.bid_qty
            + static_cast<Wide>(market_data.ask_px) * market_data.ask_qty;
        return {total_qty, static_cast<std::int64_t>(numerator / static_cast<Wide>(total_qty))};
    }
}

#pragma once

#include "slipstream/messages.hpp"

#include <cstdint>
#include <optional>

namespace slipstream::server {
    struct QuoteContribution {
        std::uint64_t total_qty{};
        std::optional<std::int64_t> price;
    };

    [[nodiscard]] inline QuoteContribution quoteContribution(const Quote& quote) noexcept {
        const auto total_qty = static_cast<std::uint64_t>(quote.bid_qty) + quote.ask_qty;
        if (total_qty == 0) {
            return {0, std::nullopt};
        }

        __extension__ using Wide = __int128;
        const Wide numerator = static_cast<Wide>(quote.bid_px) * quote.bid_qty
            + static_cast<Wide>(quote.ask_px) * quote.ask_qty;
        return {total_qty, static_cast<std::int64_t>(numerator / static_cast<Wide>(total_qty))};
    }
}

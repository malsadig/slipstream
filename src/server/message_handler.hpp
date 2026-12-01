#pragma once

#include "slipstream/codec.hpp"

#include <chrono>
#include <optional>

namespace slipstream::server {
    enum class FeedRole {
        MarketData,
        OrderEntry,
        Console,
    };

    using ReceiveTime = std::chrono::steady_clock::time_point;

    class IMessageHandler {
    public:
        virtual ~IMessageHandler() = default;

        // The transport retains ownership of message; it is borrowed for this call.
        // Fatal input/processing errors throw; the run owner applies its stop policy.
        virtual void onMessage(
            FeedRole role,
            const Message& message,
            std::optional<ReceiveTime> received_at = std::nullopt
        ) = 0;
    };
}

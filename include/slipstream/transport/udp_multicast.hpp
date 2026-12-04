#pragma once

#include "slipstream/codec.hpp"
#include "slipstream/transport/unique_fd.hpp"

#include <span>
#include <string>
#include <cstdint>
#include <cstddef>

namespace slipstream::transport {
    inline constexpr std::size_t kUdpSequenceBytes = 8;
    inline constexpr std::size_t kUdpMarketDataBytes = kUdpSequenceBytes + kMarketDataWireSize;

    struct SequencedMarketData {
        std::uint64_t sequence;
        MarketData market_data;
    };

    UniqueFd makeMulticastReceiver(
        const std::string& group,
        std::uint16_t port,
        const std::string& interface
    );

    UniqueFd makeMulticastSender(
        const std::string& group,
        std::uint16_t port,
        const std::string& interface
    );

    void sendUdpMarketData(
        int fd,
        std::uint64_t sequence,
        std::span<const std::byte> frame
    );

    SequencedMarketData decodeUdpMarketData(std::span<const std::byte> packet);
}
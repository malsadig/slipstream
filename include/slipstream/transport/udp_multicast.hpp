#pragma once

#include "slipstream/codec.hpp"
#include "slipstream/transport/unique_fd.hpp"

#include <span>
#include <string>
#include <cstdint>
#include <cstddef>

namespace slipstream::transport {
    inline constexpr std::size_t kUdpSequenceBytes = 8;
    inline constexpr std::size_t kUdpQuoteBytes = kUdpSequenceBytes + kQuoteWireSize;

    struct SequencedBytes {
        std::uint64_t sequence;
        Quote quote;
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

    void sendUdpQuote(
        int fd,
        std::uint64_t sequence,
        std::span<const std::byte> frame
    );

    SequencedBytes decodeUdpQuote(std::span<const std::byte> packet);
}
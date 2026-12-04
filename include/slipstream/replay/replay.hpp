#pragma once

#include "slipstream/replay/csv.hpp"

#include <vector>
#include <cstdint>
#include <chrono>
#include <cstddef>
#include <ostream>
#include <istream>
#include <functional>
#include <span>

namespace slipstream::replay {
    using ReplayWait = std::function<bool(std::chrono::steady_clock::time_point)>;
    // The encoded frame is borrowed for the duration of the call. Throw on write failure.
    using FrameWriter = std::function<void(std::span<const std::byte>)>;

    std::vector<std::uint64_t> replayOffsetsNs(const std::vector<CsvRow>& rows);

    // Supply the offsets returned by replayOffsetsNs for the same unfiltered rows.
    std::size_t replayRows(const std::vector<CsvRow>& rows, std::span<const std::uint64_t> offsets,
        MessageType selection, const FrameWriter& write_frame,
        std::chrono::system_clock::time_point replay_start, bool paced = true,
        const ReplayWait& wait = {});

    std::size_t replayRows(const std::vector<CsvRow>& rows, MessageType selection, 
        std::ostream& output, std::chrono::system_clock::time_point replay_start,
        bool paced = true, const ReplayWait& wait = {});

    void validateOrderResponses(std::istream& input);
}

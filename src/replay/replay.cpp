#include "slipstream/replay/replay.hpp"
#include "slipstream/codec.hpp"
#include "slipstream/stream_decoder.hpp"

#include <stdexcept>
#include <string>
#include <array>
#include <thread>
#include <variant>
#include <iostream>

namespace slipstream::replay {
    std::vector<std::uint64_t> replayOffsetsNs(const std::vector<CsvRow>& rows) {
        std::vector<std::uint64_t> offsets{};

        if (rows.empty()) {
            return offsets;
        }

        const auto& first = rows.front();
        const auto origin = parseTimeOfDayNs(first.fields[0], first.line_number);
        offsets.reserve(rows.size());
        offsets.push_back(0);

        std::uint64_t prevTimestamp = origin;

        for (std::size_t i = 1; i < rows.size(); ++i) {
            const auto& row = rows[i];
            const auto timestamp = parseTimeOfDayNs(row.fields[0], row.line_number);
            if (timestamp < prevTimestamp) {
                throw std::runtime_error("Timestamp is smaller than prev timestamp on line " + std::to_string(row.line_number));
            }
            offsets.push_back(timestamp - origin);
            prevTimestamp = timestamp;
        }

        return offsets;
    }

    std::size_t replayRows(const std::vector<CsvRow>& rows, std::span<const std::uint64_t> offsets,
        MessageType selection, const FrameWriter& write_frame,
        std::chrono::system_clock::time_point replay_start, bool paced, const ReplayWait& wait) {
        if (selection != MessageType::MARKET_DATA && selection != MessageType::ORDER_REQUEST) {
            throw std::runtime_error("Selection must be of type MARKET_DATA or ORDER_REQUEST.");
        }

        if (offsets.size() != rows.size()) {
            throw std::invalid_argument("Replay requires one timestamp offset per CSV row.");
        }

        const auto start_count = std::chrono::duration_cast<std::chrono::nanoseconds>(
            replay_start.time_since_epoch()
        ).count();

        if (start_count < 0) {
            throw std::runtime_error("Cannot have a negative start count.");
        }

        std::uint64_t start = start_count;

        std::array<std::byte, kMarketDataWireSize> buffer{};

        std::size_t emittedFrames{0};

        const auto wall_now = std::chrono::system_clock::now();
        const auto steady_now = std::chrono::steady_clock::now();
        const auto steady_start = steady_now + (replay_start - wall_now);

        const auto waitUntil = [&](std::chrono::steady_clock::time_point deadline) {
            if (wait) {
                return wait(deadline);
            }

            std::this_thread::sleep_until(deadline);
            return true;
        };

        bool stopped{false};

        for (auto idx{0uz}; idx < rows.size(); ++idx) {
            const auto& row = rows[idx];
            const auto& type = row.fields[1];

            if (type != "Q" && type != "T") {
                throw std::runtime_error(
                    "Invalid row type at line " + std::to_string(row.line_number));
            }

            if ((selection == MessageType::MARKET_DATA && type == "T") ||
                (selection == MessageType::ORDER_REQUEST && type == "Q")) {
                continue;
            }

            const auto timestamp_ns = start + offsets[idx];

            EncodeResult result{};

            if (selection == MessageType::MARKET_DATA) {
                const auto marketData = parseMarketData(row, timestamp_ns);
                result = encode(marketData, buffer);
            } else {
                const auto request = orderRequestFromTrade(
                    row,
                    timestamp_ns,
                    static_cast<std::int64_t>(idx + 1)
                );
                result = encode(request, buffer);
            }

            if (result.error != CodecError::NONE) {
                throw std::runtime_error("Error encoding row #" + std::to_string(idx));
            }

            if (paced && !waitUntil(steady_start + std::chrono::nanoseconds(offsets[idx]))) {
                stopped = true;
                break;
            }

            write_frame(std::span<const std::byte>{buffer}.first(result.bytes_written));
            ++emittedFrames;

            std::string line = selection == MessageType::MARKET_DATA ? "[MD]" : "[OE]";

            line += " replay_ts_ns=" + std::to_string(timestamp_ns);

            if (selection == MessageType::ORDER_REQUEST) {
                line += " client_order_id=" + std::to_string(idx + 1);
            }

            line += " source_csv=";
            for (std::size_t column = 0; column < row.fields.size(); ++column) {
                if (column != 0) {
                    line += ',';
                }
                line += row.fields[column];
            }
            line += '\n';

            std::cerr.write(
                line.data(),
                static_cast<std::streamsize>(line.size())
            );
        }

        if (paced && !stopped && !offsets.empty()) {
            (void)waitUntil(
                steady_start + std::chrono::nanoseconds(offsets.back())
            );
        }

        return emittedFrames;
    }

    std::size_t replayRows(const std::vector<CsvRow>& rows, MessageType selection,
        std::ostream& output, std::chrono::system_clock::time_point replay_start,
        bool paced, const ReplayWait& wait) {
        const auto offsets = replayOffsetsNs(rows);
        const auto write_frame = [&](std::span<const std::byte> frame) {
            output.write(reinterpret_cast<const char*>(frame.data()),
                static_cast<std::streamsize>(frame.size()));
            if (paced) {
                output.flush();
            }
            if (!output) {
                throw std::runtime_error("Error writing replay frame.");
            }
        };

        const auto emitted = replayRows(rows, offsets, selection, write_frame, replay_start, paced, wait);
        output.flush();
        if (!output) {
            throw std::runtime_error("Error in output after loop.");
        }

        return emitted;
    }

    void validateOrderResponses(std::istream& input) {
        StreamDecoder decoder{};
        StreamDecodeResult result{};
        std::array<std::byte, 64> buffer{};

        while (input) {
            input.read(
                reinterpret_cast<char*>(buffer.data()),
                static_cast<std::streamsize>(buffer.size())
            );
            const auto count = input.gcount();

            if (count > 0) {
                decoder.feed(
                    std::span<const std::byte>{buffer}.first(
                        static_cast<std::size_t>(count)
                    ),
                    result
                );

                if (result.error != CodecError::NONE) {
                    throw std::runtime_error("Decoder error.");
                }

                for (const auto& message : result.messages) {
                    if (!std::holds_alternative<OrderResponse>(message)) {
                        throw std::runtime_error("Expected an OrderResponse message.");
                    }
                }
            }
        }

        if (input.bad() || !input.eof()) {
            throw std::runtime_error("Error after input read loop.");
        }

        if (decoder.finish() != CodecError::NONE) {
            throw std::runtime_error("Error with decoder finish");
        }
    }
}

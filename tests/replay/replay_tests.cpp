#include "slipstream/codec.hpp"
#include "slipstream/replay/replay.hpp"

#include <array>
#include <cassert>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <span>
#include <sstream>
#include <stdexcept>
#include <string>
#include <variant>
#include <vector>

using namespace slipstream::replay;
using namespace std::chrono_literals;

static void testReplay() {
    std::istringstream csv{
        "Timestamp,Type,Symbol,BidPrice,BidQty,AskPrice,AskQty,Price,Qty,Aggressor\n"
        "09:30:00.000,Q,ABC,10,1,11,2,,,\n"
        "09:30:00.003,T,ABC,,,,,10,1,B\n"
        "09:30:00.005,Q,ABC,10,2,11,3,,,\n"
        "09:30:00.009,T,ABC,,,,,11,2,S\n"
        "09:30:00.020,Q,ABC,11,1,12,2,,,\n"
    };
    const auto rows = readCsvRows(csv);
    const auto offsets = replayOffsetsNs(rows);
    const auto start = std::chrono::system_clock::time_point{1s};

    std::vector<std::chrono::steady_clock::time_point> deadlines;
    std::vector<OrderRequest> requests;
    std::string written;
    const auto write = [&](std::span<const std::byte> frame) {
        const auto decoded = decodeOne(frame);
        assert(decoded.status == DecodeStatus::COMPLETE);
        assert(decoded.bytes_consumed == frame.size());
        requests.push_back(std::get<OrderRequest>(*decoded.message));
        written.append(reinterpret_cast<const char*>(frame.data()), frame.size());
    };
    const auto wait = [&](std::chrono::steady_clock::time_point deadline) {
        deadlines.push_back(deadline);
        return true;
    };

    const auto count = replayRows(rows, offsets, MessageType::ORDER_REQUEST, write, start, true, wait);
    assert(count == 2 && requests.size() == 2);
    assert(requests[0].client_order_id == 2 && requests[0].ts_ns == 1'003'000'000);
    assert(requests[1].client_order_id == 4 && requests[1].ts_ns == 1'009'000'000);
    assert(deadlines.size() == 3);
    assert(deadlines[1] - deadlines[0] == 6ms);
    assert(deadlines[2] - deadlines[1] == 11ms); // Wait through the last market-data update.

    std::ostringstream file;
    const auto file_count = replayRows(rows, MessageType::ORDER_REQUEST, file, start, false);
    assert(file_count == count && file.str() == written);

    std::size_t waits{};
    requests.clear();
    const auto stopped = replayRows(rows, offsets, MessageType::ORDER_REQUEST, write, start, true,
        [&](auto) { return ++waits == 1; });
    assert(stopped == 1 && requests.size() == 1 && requests[0].client_order_id == 2);
    assert(waits == 2);
}

static std::string encodedFrame(const auto& message) {
    std::array<std::byte, kOrderResponseWireSize> bytes{};
    const auto result = encode(message, bytes);
    assert(result.error == CodecError::NONE);
    return {reinterpret_cast<const char*>(bytes.data()), result.bytes_written};
}

static void testResponseValidation() {
    const auto response = encodedFrame(OrderResponse{});
    std::istringstream empty;
    validateOrderResponses(empty);
    std::istringstream multiple{response + response + response};
    validateOrderResponses(multiple);

    const auto expectInvalid = [](const std::string& bytes) {
        std::istringstream input{bytes};
        try {
            validateOrderResponses(input);
        } catch (const std::runtime_error&) {
            return;
        }
        assert(false && "Invalid response stream passed validation");
    };
    auto invalid_version = response;
    invalid_version[3] = 0;
    expectInvalid(response + invalid_version);
    expectInvalid(response + encodedFrame(Heartbeat{}));
    expectInvalid(response + response.substr(0, response.size() - 1));
}

int main() {
    testReplay();
    testResponseValidation();
}

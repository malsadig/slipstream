//WIRE RULES:
// 1. all integers are little-endian
// 2. fields have no padding
// 3. prices are signed 64-bit integers multiplied by 10,000
// 4. symbols occupy exactly 12 bytes
//
// These structs hold values; the codec produces the wire format.

#pragma once

#include <cstdint>
#include <cstddef>
#include <optional>

#pragma pack(push, 1)

inline constexpr std::uint8_t kProtocolVersion{1};

struct Heartbeat {
    uint64_t ts_ns{};

    bool operator==(const Heartbeat&) const = default;
};

enum class MessageType : std::uint8_t {
    INVALID = 0,  // Local unset value; not a valid wire message.
    MARKET_DATA = 1,
    ORDER_REQUEST = 2,
    HEARTBEAT = 3,
    SESSION_CONTROL = 4,
    ORDER_RESPONSE = 10,
};

struct Header {
    uint16_t body_len{}; // Length of body only; header excluded
    MessageType msg_type{MessageType::INVALID};
    uint8_t version{kProtocolVersion};
};

// Top-of-book market-data update.
struct MarketData {
    char symbol[12]{}; // 12 byte, ASCII, null-padded, not null-terminated if full
    uint64_t ts_ns{}; // Nanoseconds since Unix epoch
    uint32_t bid_qty{};
    int64_t bid_px{}; // Fixed point ×10,000
    uint32_t ask_qty{};
    int64_t ask_px{}; // Fixed point ×10,000

    bool operator==(const MarketData&) const = default;
};

enum class OrderSide : char {
    BUY = 'B',
    SELL = 'S',
    UNKNOWN = '?'
};

// Submitted order request; acceptance does not imply an execution.
struct OrderRequest {
    char symbol[12]{};
    uint64_t ts_ns{};
    uint32_t qty{};
    int64_t limit_px{};
    OrderSide side{OrderSide::UNKNOWN}; // 'B', 'S', or '?' if unknown
    int64_t client_order_id{}; // Client-assigned request identifier

    bool operator==(const OrderRequest&) const = default;
};

enum class SessionState : std::uint8_t {
    OPEN = 0,
    HALT = 1,
    CLOSE = 2
};

struct SessionControl {
    uint64_t ts_ns{};
    SessionState state{SessionState::OPEN};

    bool operator==(const SessionControl&) const = default;
};

enum class OrderStatus : char {
    ACCEPTED = 'A',
    REJECTED = 'R'
};

struct OrderResponse {
    uint64_t order_id{}; // Gateway-assigned identifier for this decision
    char symbol[12]{};
    OrderStatus status{OrderStatus::REJECTED};
    uint64_t ts_ns{};
    int64_t client_order_id{}; // Echoed from the request
    OrderSide side{OrderSide::BUY};
    uint32_t qty{};
    int64_t limit_px{};

    bool operator==(const OrderResponse&) const = default;
};

#pragma pack(pop)

static_assert(sizeof(Heartbeat) == 8);
static_assert(sizeof(Header) == 4);
static_assert(sizeof(MarketData) == 44);
static_assert(sizeof(OrderRequest) == 41);
static_assert(sizeof(SessionControl) == 9);
static_assert(sizeof(OrderResponse) == 50);

inline constexpr std::uint8_t kSymbolSize{12};
inline constexpr std::uint8_t kHeaderSize{sizeof(Header)}; // 4

inline constexpr std::uint8_t kMarketDataSize{sizeof(MarketData)}; // 44
inline constexpr std::uint8_t kHeartbeatSize{sizeof(Heartbeat)}; // 8
inline constexpr std::uint8_t kOrderRequestSize{sizeof(OrderRequest)}; // 41
inline constexpr std::uint8_t kSessionControlSize{sizeof(SessionControl)}; // 9
inline constexpr std::uint8_t kOrderResponseSize{sizeof(OrderResponse)}; // 50

inline constexpr std::uint8_t kHeartbeatWireSize{kHeaderSize + kHeartbeatSize}; // 12
inline constexpr std::uint8_t kMarketDataWireSize{kHeaderSize + kMarketDataSize}; // 48
inline constexpr std::uint8_t kOrderRequestWireSize{kHeaderSize + kOrderRequestSize}; // 45
inline constexpr std::uint8_t kSessionControlWireSize{kHeaderSize + kSessionControlSize}; // 13
inline constexpr std::uint8_t kOrderResponseWireSize{kHeaderSize + kOrderResponseSize}; // 54

// each new message type will require a constexpr entry above, and a switch case here
constexpr std::optional<std::size_t> bodySize(MessageType messageType) noexcept {
    switch (messageType) {
        case MessageType::MARKET_DATA:
            return kMarketDataSize;

        case MessageType::ORDER_REQUEST:
            return kOrderRequestSize;

        case MessageType::HEARTBEAT:
            return kHeartbeatSize;

        case MessageType::SESSION_CONTROL:
            return kSessionControlSize;
        
        case MessageType::ORDER_RESPONSE:
            return kOrderResponseSize;

        case MessageType::INVALID:
            return std::nullopt;
    }

    return std::nullopt;
}

constexpr std::optional<std::size_t> wireSize(MessageType messageType) noexcept {
    return bodySize(messageType).transform(
        [](std::size_t bodySize) {
            return kHeaderSize + bodySize;
        }
    );
}

static_assert(wireSize(MessageType::MARKET_DATA).value() == 48);
static_assert(!wireSize(MessageType::INVALID));
static_assert(wireSize(MessageType::ORDER_RESPONSE).value() == 54);

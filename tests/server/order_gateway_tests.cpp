#include "trading/order_gateway.hpp"

#include <array>
#include <cassert>
#include <cstdint>
#include <vector>

using namespace slipstream::server;

class CapturingReports final : public IReportSink {
public:
    void publish(const ReportSnapshot& report) override { snapshots.push_back(report); }
    std::vector<ReportSnapshot> snapshots;
};

class CapturingResponses final : public IResponseSink {
public:
    void send(OrderResponse response) override { responses.push_back(response); }
    void send(SessionControl control) override { controls.push_back(control); }
    void send(Heartbeat) override { assert(false); }

    std::vector<OrderResponse> responses;
    std::vector<SessionControl> controls;
};

int main() {
    CapturingReports reports;
    CapturingResponses outbound;
    DecisionEngine decisions{10, 0, 1000}; // 10% participation-proxy cap
    LatencySamples latencies{10};
    OrderGateway gateway{"SYNTH1", 10, 10, reports, decisions, outbound, latencies};

    MarketData market_data{.symbol = "SYNTH1", .bid_qty = 1, .bid_px = 90, .ask_qty = 1, .ask_px = 90};
    OrderRequest request{.symbol = "SYNTH1", .qty = 2, .limit_px = 120, .side = OrderSide::BUY, .client_order_id = 42};
    for (std::uint64_t t = 0; t < 9; ++t) {
        market_data.ts_ns = t;
        gateway.onMarketData(market_data);
    }

    MarketData otherMarketData = market_data;
    otherMarketData.symbol[6] = 'X'; // SYNTH1X shares the selected prefix.
    otherMarketData.ts_ns = 1000;
    gateway.onMarketData(otherMarketData);
    gateway.onOrderRequest(request, LatencySamples::Clock::now());
    assert(outbound.responses.empty());
    assert(decisions.displayedQty() == 18);
    assert(reports.snapshots.size() == 9);
    assert(reports.snapshots.back().ts_ns == 8);
    assert(reports.snapshots.back().vwap_px == 90);
    assert(reports.snapshots.back().window_updates == 9);
    assert(reports.snapshots.back().has_vwap);
    assert((reports.snapshots.back().symbol ==
        std::array<char, kSymbolSize>{'S', 'Y', 'N', 'T', 'H', '1'}));

    // The tenth market-data update completes warm-up, even though it clears both sides of the top of book.
    MarketData cancel{.symbol = "SYNTH1", .ts_ns = 10};
    gateway.onMarketData(cancel);
    gateway.onOrderRequest(request, LatencySamples::Clock::now());
    assert(outbound.responses.size() == 1);
    assert(outbound.responses.back().status == OrderStatus::REJECTED);
    assert(outbound.responses.back().order_id == 1);
    assert(decisions.sessionVwap() == 90);

    const SessionControl halt{.state = SessionState::HALT};
    gateway.onControl(halt);
    market_data.ts_ns = 20;
    market_data.bid_px = 120;
    market_data.ask_px = 120;
    gateway.onMarketData(market_data);
    gateway.onOrderRequest(request, LatencySamples::Clock::now());
    assert(outbound.responses.size() == 1);
    assert(decisions.displayedQty() == 20);
    assert(decisions.sessionVwap() == 93);
    assert(reports.snapshots.back().vwap_px == 120);
    assert(reports.snapshots.back().window_updates == 1);

    const SessionControl open{.state = SessionState::OPEN};
    gateway.onControl(open);
    assert((outbound.controls == std::vector<SessionControl>{halt, open}));

    OrderRequest otherRequest = request;
    otherRequest.symbol[6] = 'X';
    gateway.onOrderRequest(otherRequest, LatencySamples::Clock::now());
    assert(outbound.responses.size() == 1);

    // The buy equals the refreshed rolling VWAP and reaches the cap exactly.
    gateway.onOrderRequest(request, LatencySamples::Clock::now());
    assert(outbound.responses.size() == 2);
    assert(outbound.responses.back() == (OrderResponse{
        .order_id = 2, .symbol = "SYNTH1", .status = OrderStatus::ACCEPTED,
        .client_order_id = 42, .side = OrderSide::BUY, .qty = 2, .limit_px = 120
    }));

    request.side = OrderSide::SELL;
    request.qty = 1;
    ++request.client_order_id;
    gateway.onOrderRequest(request, LatencySamples::Clock::now());
    assert(outbound.responses.size() == 3);
    assert(outbound.responses.back().status == OrderStatus::REJECTED);
    assert(outbound.responses.back().order_id == 3);
    assert(outbound.responses.back().side == OrderSide::SELL);
    assert(decisions.acceptedQty() == 2);
    assert(latencies.summarize().count == 3);

    cancel.ts_ns = 31;
    gateway.onMarketData(cancel);
    assert(reports.snapshots.size() == 12);
    assert(reports.snapshots.back().ts_ns == 31);
    assert(reports.snapshots.back().window_updates == 0);
    assert(!reports.snapshots.back().has_vwap);
    assert(decisions.sessionVwap() == 93);

    // A market-data update that rounds to a price of zero still counts in both averages.
    market_data.ts_ns = 32;
    market_data.bid_px = -1;
    market_data.ask_px = 0;
    gateway.onMarketData(market_data);
    assert(reports.snapshots.back().has_vwap && reports.snapshots.back().vwap_px == 0);
    assert(decisions.sessionVwap() == 84);
}

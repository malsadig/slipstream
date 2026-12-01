#include "trading/l1_handler.hpp"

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

class CapturingOrders final : public IOrderSink {
public:
    void send(NewOrder order) override { orders.push_back(order); }
    void send(SessionControl control) override { controls.push_back(control); }
    void send(Heartbeat) override { assert(false); }

    std::vector<NewOrder> orders;
    std::vector<SessionControl> controls;
};

int main() {
    CapturingReports reports;
    CapturingOrders outbound;
    DecisionEngine decisions{10, 0, 1000}; // 10% participation cap
    LatencySamples latencies{10};
    L1Handler handler{"SYNTH1", 10, 10, reports, decisions, outbound, latencies};

    Quote quote{.symbol = "SYNTH1", .bid_qty = 1, .bid_px = 90, .ask_qty = 1, .ask_px = 90};
    Trade trade{.symbol = "SYNTH1", .qty = 2, .px = 120, .aggressor = Aggressor::BUY, .id = 42};
    for (std::uint64_t t = 0; t < 9; ++t) {
        quote.ts_ns = t;
        handler.onQuote(quote);
    }

    Quote otherQuote = quote;
    otherQuote.symbol[6] = 'X'; // SYNTH1X shares the selected prefix.
    otherQuote.ts_ns = 1000;
    handler.onQuote(otherQuote);
    handler.onTrade(trade, LatencySamples::Clock::now());
    assert(outbound.orders.empty());
    assert(decisions.marketQty() == 18);
    assert(reports.snapshots.size() == 9);
    assert(reports.snapshots.back().ts_ns == 8);
    assert(reports.snapshots.back().vwap_px == 90);
    assert(reports.snapshots.back().window_quotes == 9);
    assert(reports.snapshots.back().has_vwap);
    assert((reports.snapshots.back().symbol ==
        std::array<char, kSymbolSize>{'S', 'Y', 'N', 'T', 'H', '1'}));

    // The tenth quote completes warm-up, even though it clears both book levels.
    Quote cancel{.symbol = "SYNTH1", .ts_ns = 10};
    handler.onQuote(cancel);
    handler.onTrade(trade, LatencySamples::Clock::now());
    assert(outbound.orders.size() == 1);
    assert(outbound.orders.back().status == OrderStatus::REJECTED);
    assert(outbound.orders.back().client_order_id == 1);
    assert(decisions.sessionVwap() == 90);

    const SessionControl halt{.state = SessionState::HALT};
    handler.onControl(halt);
    quote.ts_ns = 20;
    quote.bid_px = 120;
    quote.ask_px = 120;
    handler.onQuote(quote);
    handler.onTrade(trade, LatencySamples::Clock::now());
    assert(outbound.orders.size() == 1);
    assert(decisions.marketQty() == 20);
    assert(decisions.sessionVwap() == 93);
    assert(reports.snapshots.back().vwap_px == 120);
    assert(reports.snapshots.back().window_quotes == 1);

    const SessionControl open{.state = SessionState::OPEN};
    handler.onControl(open);
    assert((outbound.controls == std::vector<SessionControl>{halt, open}));

    Trade otherTrade = trade;
    otherTrade.symbol[6] = 'X';
    handler.onTrade(otherTrade, LatencySamples::Clock::now());
    assert(outbound.orders.size() == 1);

    // The buy equals the refreshed rolling VWAP and reaches the cap exactly.
    handler.onTrade(trade, LatencySamples::Clock::now());
    assert(outbound.orders.size() == 2);
    assert(outbound.orders.back() == (NewOrder{
        .client_order_id = 2, .symbol = "SYNTH1", .status = OrderStatus::ACCEPTED,
        .trade_id = 42, .side = OrderSide::BUY, .qty = 2, .limit_px = 120
    }));

    trade.aggressor = Aggressor::SELL;
    trade.qty = 1;
    ++trade.id;
    handler.onTrade(trade, LatencySamples::Clock::now());
    assert(outbound.orders.size() == 3);
    assert(outbound.orders.back().status == OrderStatus::REJECTED);
    assert(outbound.orders.back().client_order_id == 3);
    assert(outbound.orders.back().side == OrderSide::SELL);
    assert(decisions.acceptedQty() == 2);
    assert(latencies.summarize().count == 3);

    cancel.ts_ns = 31;
    handler.onQuote(cancel);
    assert(reports.snapshots.size() == 12);
    assert(reports.snapshots.back().ts_ns == 31);
    assert(reports.snapshots.back().window_quotes == 0);
    assert(!reports.snapshots.back().has_vwap);
    assert(decisions.sessionVwap() == 93);

    // A quote that rounds to a price of zero still counts in both averages.
    quote.ts_ns = 32;
    quote.bid_px = -1;
    quote.ask_px = 0;
    handler.onQuote(quote);
    assert(reports.snapshots.back().has_vwap && reports.snapshots.back().vwap_px == 0);
    assert(decisions.sessionVwap() == 84);
}

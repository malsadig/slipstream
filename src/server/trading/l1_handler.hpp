#pragma once

#include "reporting/latency_samples.hpp"
#include "reporting/report_sink.hpp"
#include "trading/decision_engine.hpp"
#include "trading/order_sink.hpp"
#include "trading/quote_state.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <string>
#include <string_view>

namespace slipstream::server {
    class L1Handler {
    public:
        L1Handler(std::string_view symbol, std::uint64_t window_ns, std::size_t capacity,
            IReportSink& reports, DecisionEngine& decisions, IOrderSink& orders,
            LatencySamples& latencies)
            : symbol_(symbol),
              symbol_matchable_(symbol.size() <= kSymbolSize
                  && symbol.find('\0') == std::string_view::npos),
              quotes_(window_ns, capacity), reports_(reports), decisions_(decisions),
              orders_(orders), latencies_(latencies) {}

        void onQuote(const Quote& quote) {
            if (!matches(quote.symbol)) {
                return;
            }

            const auto contribution = quotes_.onQuote(quote);
            decisions_.onQuote(contribution);

            const auto vwap = quotes_.vwap();
            ReportSnapshot report{};
            report.ts_ns = quote.ts_ns;
            std::copy_n(quote.symbol, report.symbol.size(), report.symbol.begin());
            report.window_quotes = quotes_.windowQuotes();
            report.vwap_px = vwap.value_or(0);
            report.has_vwap = vwap.has_value();
            reports_.publish(report);
        }

        void onTrade(const Trade& trade, LatencySamples::Clock::time_point received_at) {
            if (!matches(trade.symbol) || !quotes_.warmedUp() || session_state_ != SessionState::OPEN) {
                return;
            }

            const auto status = decisions_.decide(trade, quotes_.book(), quotes_.vwap());
            if (last_order_id_ == std::numeric_limits<std::uint64_t>::max()) {
                throw std::overflow_error("Order IDs exhausted");
            }

            NewOrder order{};
            order.client_order_id = ++last_order_id_;
            std::copy_n(trade.symbol, kSymbolSize, order.symbol);
            order.status = status;
            order.trade_id = trade.id;
            order.side = trade.aggressor == Aggressor::BUY ? OrderSide::BUY : OrderSide::SELL;
            order.qty = trade.qty;
            order.limit_px = trade.px;

            orders_.send(order);
            latencies_.record(received_at, LatencySamples::Clock::now());
        }

        void onControl(const SessionControl& control) {
            orders_.send(control);
            session_state_ = control.state;
        }

    private:
        bool matches(const char (&raw)[kSymbolSize]) const noexcept {
            if (!symbol_matchable_) {
                return false;
            }

            const auto length = symbol_.size();
            return (length == kSymbolSize || raw[length] == '\0')
                && std::string_view{raw, length} == std::string_view{symbol_};
        }

        std::string symbol_;
        bool symbol_matchable_;
        QuoteState quotes_;
        IReportSink& reports_;
        DecisionEngine& decisions_;
        IOrderSink& orders_;
        LatencySamples& latencies_;
        std::uint64_t last_order_id_{};
        SessionState session_state_{SessionState::OPEN};
    };
}

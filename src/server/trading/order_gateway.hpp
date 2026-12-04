#pragma once

#include "reporting/latency_samples.hpp"
#include "reporting/report_sink.hpp"
#include "trading/decision_engine.hpp"
#include "trading/response_sink.hpp"
#include "trading/market_data_state.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <string>
#include <string_view>

namespace slipstream::server {
    class OrderGateway {
    public:
        OrderGateway(std::string_view symbol, std::uint64_t window_ns, std::size_t capacity,
            IReportSink& reports, DecisionEngine& decisions, IResponseSink& responses,
            LatencySamples& latencies)
            : symbol_(symbol),
              symbol_matchable_(symbol.size() <= kSymbolSize
                  && symbol.find('\0') == std::string_view::npos),
              market_data_(window_ns, capacity), reports_(reports), decisions_(decisions),
              responses_(responses), latencies_(latencies) {}

        void onMarketData(const MarketData& market_data) {
            if (!matches(market_data.symbol)) {
                return;
            }

            const auto contribution = market_data_.onMarketData(market_data);
            decisions_.onMarketData(contribution);

            const auto vwap = market_data_.vwap();
            ReportSnapshot report{};
            report.ts_ns = market_data.ts_ns;
            std::copy_n(market_data.symbol, report.symbol.size(), report.symbol.begin());
            report.window_updates = market_data_.windowUpdates();
            report.vwap_px = vwap.value_or(0);
            report.has_vwap = vwap.has_value();
            reports_.publish(report);
        }

        void onOrderRequest(const OrderRequest& request, LatencySamples::Clock::time_point received_at) {
            if (!matches(request.symbol) || !market_data_.warmedUp() || session_state_ != SessionState::OPEN) {
                return;
            }

            const auto status = decisions_.decide(request, market_data_.topOfBook(), market_data_.vwap());
            if (last_order_id_ == std::numeric_limits<std::uint64_t>::max()) {
                throw std::overflow_error("Order IDs exhausted");
            }

            OrderResponse response{};
            response.order_id = ++last_order_id_;
            std::copy_n(request.symbol, kSymbolSize, response.symbol);
            response.status = status;
            response.client_order_id = request.client_order_id;
            response.side = request.side == OrderSide::BUY ? OrderSide::BUY : OrderSide::SELL;
            response.qty = request.qty;
            response.limit_px = request.limit_px;

            responses_.send(response);
            latencies_.record(received_at, LatencySamples::Clock::now());
        }

        void onControl(const SessionControl& control) {
            responses_.send(control);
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
        MarketDataState market_data_;
        IReportSink& reports_;
        DecisionEngine& decisions_;
        IResponseSink& responses_;
        LatencySamples& latencies_;
        std::uint64_t last_order_id_{};
        SessionState session_state_{SessionState::OPEN};
    };
}

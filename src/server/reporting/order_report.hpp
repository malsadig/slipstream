#pragma once

#include "trading/decision_engine.hpp"
#include "latency_samples.hpp"

#include <cmath>
#include <cstdint>
#include <iomanip>
#include <optional>
#include <ostream>
#include <stdexcept>
#include <string_view>

namespace slipstream::server {
    inline void printOrderReport(
        std::ostream& out,
        std::string_view symbol,
        const DecisionEngine& decisions,
        std::uint32_t cap_x10000,
        const LatencySummary& latency
    ) {
        const auto displayed = decisions.displayedQty();
        const auto accepted = decisions.acceptedQty();
        const auto benchmark = decisions.sessionVwap();

        // Exact formatting of a fixed-point price, including INT64_MIN.
        const auto printPrice = [&](std::optional<std::int64_t> px) {
            if (!px) {
                out << "N/A";
                return;
            }

            const auto magnitude = *px < 0
                ? std::uint64_t{0} - static_cast<std::uint64_t>(*px)
                : static_cast<std::uint64_t>(*px);

            if (*px < 0) {
                out << '-';
            }

            out << magnitude / 10'000 << '.'
                << std::setfill('0') << std::setw(4)
                << magnitude % 10'000
                << std::setfill(' ');
        };

        const auto printParticipationProxy = [&] {
            if (displayed == 0) {
                out << "N/A";
            } else {
                out << 100.0L * static_cast<long double>(accepted)
                        / static_cast<long double>(displayed)
                    << '%';
            }
        };

        out << std::dec << std::fixed << std::setprecision(2)
            << "\n=== SLIPSTREAM ORDER REPORT ===\n"
            << "symbol              " << symbol << '\n'
            << "basis               accepted order requests; "
            "displayed qty is summed displayed size\n"
            << "displayed qty       " << displayed << '\n'
            << "accepted qty        " << accepted << " (";

        printParticipationProxy();
        out << ")\n";

        out << "avg limit price     ";
        printPrice(decisions.averageAcceptedLimitPrice());
        out << " (accepted orders)\n";

        out << "session VWAP        ";
        printPrice(benchmark);
        out << '\n';

        out << "limit vs VWAP       ";
        if (accepted == 0 || !benchmark || *benchmark == 0) {
            out << "N/A\n";
        } else {
            const long double qty = accepted;
            const long double v = *benchmark;
            const long double signed_qty =
                2.0L * static_cast<long double>(decisions.acceptedBuyQty()) - qty;

            const long double cost =
                static_cast<long double>(decisions.signedAcceptedNotional())
                - v * signed_qty;

            const long double bps =
                10'000.0L * cost / (std::abs(v) * qty);

            out << bps << " bps ("
                << (bps < 0 ? "favorable"
                    : bps > 0 ? "unfavorable" : "flat")
                << "; side-adjusted)\n";
        }

        out << "participation proxy ";
        printParticipationProxy();
        
        out << " (cap "
            << static_cast<long double>(cap_x10000) / 100.0L
            << "%)\n";

        
        out << "order-request-to-response samples " << latency.count << '\n';

        const auto printLatency = [&](const char* label, std::uint64_t ns) {
            out << label;

            if (latency.count == 0) {
                out << "N/A";
            } else {
                out << std::setprecision(3)
                    << static_cast<long double>(ns) / 1'000.0L
                    << " us";
            }

            out << '\n';
        };

        printLatency("order-request-to-response p50   ", latency.p50_ns);
        printLatency("order-request-to-response p99   ", latency.p99_ns);
        printLatency("order-request-to-response p99.9 ", latency.p999_ns);

        out.flush();
        if (!out) {
            throw std::runtime_error("Cannot print order report");
        }
    }

}
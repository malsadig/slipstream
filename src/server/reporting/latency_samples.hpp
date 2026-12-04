#pragma once

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <vector>

namespace slipstream::server {
    struct LatencySummary {
        std::size_t count{};
        std::uint64_t p50_ns{};
        std::uint64_t p99_ns{};
        std::uint64_t p999_ns{};
    };

    class LatencySamples {
    public:
        using Clock = std::chrono::steady_clock;

        explicit LatencySamples(std::size_t capacity) : samples_(capacity) {
            if (capacity == 0) {
                throw std::invalid_argument("Latency capacity must be positive.");
            }
        }

        void record(Clock::time_point received, Clock::time_point sent) {
            if (used_ == samples_.size()) {
                throw std::runtime_error("Latency capacity exceeded; increase --latency-capacity");
            }
            if (sent < received) {
                throw std::logic_error("Negative order-request-to-response interval");
            }

            const auto ns = std::chrono::duration_cast<std::chrono::nanoseconds>(
                sent - received
            ).count();

            samples_[used_++] = static_cast<std::uint64_t>(ns);
        }

        [[nodiscard]] LatencySummary summarize() {
            if (used_ == 0) {
                return {};
            }

            std::sort(
                samples_.begin(), 
                samples_.begin() + static_cast<std::ptrdiff_t>(used_)
            );

            const auto percentile = [&](std::size_t permille) {
                const auto rank = (used_ / 1000) * permille + ((used_ % 1000) * permille + 999) / 1000;
                return samples_[rank - 1];
            };

            return {
                used_,
                percentile(500),
                percentile(990),
                percentile(999)
            };
        }


    private:
        std::vector<std::uint64_t> samples_;
        std::size_t used_{};
    };
}
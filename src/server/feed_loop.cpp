#include "feed_loop.hpp"
#include "slipstream/stream_decoder.hpp"
#include "trading/order_gateway.hpp"
#include "trading/response_sink.hpp"
#include "slipstream/transport/udp_multicast.hpp"

#include <array>
#include <limits>
#include <cerrno>
#include <cstddef>
#include <span>
#include <stdexcept>
#include <string>
#include <system_error>
#include <variant>
#include <poll.h>
#include <sys/socket.h>

#include <iostream>
#include <string_view>
#include <unistd.h>

#include <chrono>

namespace slipstream::server {
    namespace {
        [[noreturn]] void fail(const char* feed, const char* reason) {
            throw std::runtime_error(std::string{feed} + ": " + reason);
        }

        class ConsoleInput {
        public:
            int fd() const noexcept {
                return fd_;
            }

            bool consume(short events, OrderGateway& gateway) {
                if (events & POLLNVAL) {
                    fd_ = -1;
                    return false;
                }

                if (events & POLLERR) {
                    throw std::runtime_error("Console input error");
                }

                if (!(events & (POLLIN | POLLHUP))) {
                    return false;
                }

                std::array<char, 128> bytes{};
                const auto count = ::read(fd_, bytes.data(), bytes.size());

                if (count == -1) {
                    const int error = errno;
                    if (error == EINTR || error == EAGAIN || error == EWOULDBLOCK) {
                        return false;
                    }

                    throw std::system_error(error, std::generic_category(), "Console read");
                }
                
                if (count == 0) {
                    fd_ = -1;
                    return finishLine(gateway);
                }

                for (auto i{0uz}; i < static_cast<std::size_t>(count); ++i) {
                    const char c = bytes[i];

                    if (c == '\n') {
                        if (finishLine(gateway)) {
                            return true;
                        }
                    } else if (!overlong_) {
                        if (used_ == line_.size()) {
                            overlong_ = true;
                        } else {
                            line_[used_++] = c;
                        }
                    }
                }
                return false;
            }
        private:
            bool finishLine(OrderGateway& gateway) {
                if (overlong_) {
                    used_ = 0;
                    overlong_ = false;
                    std::cerr << "Console command too long" << '\n';
                    return false;
                }

                std::string_view command{line_.data(), used_};

                used_ = 0;

                if (!command.empty() && command.back() == '\r') {
                    command.remove_suffix(1);
                }
                if (command.empty()) {
                    return false;
                }

                SessionControl control{};
                if (command == "HALT") {
                    control.state = SessionState::HALT;
                } else if (command == "OPEN") {
                    control.state = SessionState::OPEN;
                } else if (command == "CLOSE") {
                    control.state = SessionState::CLOSE;
                } else {
                    std::cerr << "Commands: HALT, OPEN, or CLOSE" << '\n';
                    return false;
                }

                gateway.onControl(control);
                return control.state == SessionState::CLOSE;
            }

            int fd_{STDIN_FILENO};
            std::array<char, 64> line_{};
            std::size_t used_{};
            bool overlong_{};
        };
    }

    void runFeeds(const transport::UniqueFd& md, const transport::UniqueFd& oe,
        OrderGateway& gateway, int failure_fd, IResponseSink& responses,
        bool udp_md) {
        ConsoleInput console;

        std::array<pollfd, 4> sockets {{
            {md.get(), POLLIN, 0},
            {oe.get(), POLLIN, 0},
            {failure_fd, POLLIN, 0},
            {console.fd(), POLLIN, 0},
        }};

        std::array<StreamDecoder, 2> decoders{};

        constexpr std::array names{"MD", "OE"};

        std::array<std::byte, 4096> buffer{};

        std::array<StreamDecodeResult, 2> batches{};

        for (auto& batch : batches) {
            batch.messages.reserve(
                buffer.size() / kHeartbeatWireSize + 1
            );
        }

        using Clock = std::chrono::steady_clock;
        constexpr auto stale_interval = std::chrono::seconds{5};
        auto next_stale = Clock::now() + stale_interval;

        std::uint64_t last_md_sequence{};

        for (;;) {
            const auto now = Clock::now();
            const int timeout = now >= next_stale ? 0 : 
                static_cast<int>(
                    std::chrono::ceil<std::chrono::milliseconds>(
                        next_stale - now
                    ).count()
                );

            if (::poll(sockets.data(), sockets.size(), timeout) == -1) {
                const int error = errno;
                if (error == EINTR) {
                    continue;
                }

                throw std::system_error(error, std::generic_category(), "poll");
            }

            if (sockets[2].revents != 0) {
                fail("Reporter", "output failure or invalid control descriptor");
            }

            if (console.consume(sockets[3].revents, gateway)) {
                return; // CLOSE: existing owner cleans up sockets and reporter.
            }
            sockets[3].fd = console.fd();

            for (auto i{0uz}; i < decoders.size(); ++i) {
                const short events = sockets[i].revents;

                if (events & POLLNVAL) {
                    fail(names[i], "invalid socket descriptor");
                }

                if (!(events & (POLLIN | POLLHUP | POLLERR))) {
                    continue;
                }

                const bool is_market_data = i == 0;
                const bool datagram = udp_md && is_market_data;

                ssize_t received;
                do {
                    received = ::recv(
                        sockets[i].fd,
                        buffer.data(),
                        buffer.size(),
                        MSG_DONTWAIT | (datagram ? MSG_TRUNC : 0)
                    );
                } while (received == -1 && errno == EINTR);

                if (received == -1) {
                    const int error = errno;
                    if (error == EAGAIN || error == EWOULDBLOCK) {
                        if (events & POLLERR) {
                            fail(names[i], "socket error without readable data");
                        }
                        continue;
                    }

                    throw std::system_error(
                        error, std::generic_category(),
                        std::string{names[i]} + " recv"
                    );
                }

                if (datagram) {
                    if (received != static_cast<ssize_t>(
                            slipstream::transport::kUdpMarketDataBytes)) {
                        fail("MD", "invalid UDP datagram size");
                    }

                    const auto packet = slipstream::transport::decodeUdpMarketData(
                        std::span<const std::byte>{
                            buffer.data(), static_cast<std::size_t>(received)
                        }
                    );

                    if (last_md_sequence == std::numeric_limits<std::uint64_t>::max()) {
                        fail("MD", "sequence exhausted");
                    }

                    const auto expected = last_md_sequence + 1;
                    if (packet.sequence != expected) {
                        throw std::runtime_error(
                            "MD sequence mismatch: expected " + std::to_string(expected) +
                            ", received " + std::to_string(packet.sequence)
                        );
                    }

                    last_md_sequence = packet.sequence;
                    gateway.onMarketData(packet.market_data);
                    continue;
                }

                if (received == 0) {
                    if (decoders[i].finish() != CodecError::NONE) {
                        fail(names[i], "incomplete frame at EOF");
                    }
                    return;
                }

                const auto received_at = Clock::now();

                auto& result = batches[i];

                decoders[i].feed(
                    std::span<const std::byte>{
                        buffer.data(),
                        static_cast<std::size_t>(received)
                    },
                    result
                );

                for (const auto& message : result.messages) {
                    if (is_market_data) {
                        const auto* market_data = std::get_if<MarketData>(&message);
                        if (!market_data) {
                            throw std::runtime_error("MD requires MarketData messages");
                        }
                        gateway.onMarketData(*market_data);
                        continue;
                    }

                    next_stale = received_at + stale_interval;
                    if (const auto* request = std::get_if<OrderRequest>(&message)) {
                        gateway.onOrderRequest(*request, received_at);
                    } else if (!std::holds_alternative<Heartbeat>(message)) {
                        throw std::runtime_error("OE requires OrderRequest or Heartbeat messages");
                    }
                }

                if (result.error != CodecError::NONE) {
                    fail(names[i], "invalid frame");
                }
            }

            if (Clock::now() >= next_stale) {
                std::cerr << "OE stale: no message for at least 5 seconds\n";

                responses.send(Heartbeat{});

                next_stale = Clock::now() + stale_interval;
            }
        }
    }
}

#pragma once

#include "slipstream/stream_decoder.hpp"

#include <array>
#include <cerrno>
#include <chrono>
#include <cstddef>
#include <iostream>
#include <limits>
#include <span>
#include <stdexcept>
#include <string_view>
#include <system_error>
#include <variant>

#include <poll.h>
#include <sys/socket.h>

namespace slipstream::replay {
    class TcpResponseReader {
    public:
        explicit TcpResponseReader(int fd) : fd_(fd) {}

        bool waitUntil(std::chrono::steady_clock::time_point deadline) {
            while (!closed_) {
                const auto now = std::chrono::steady_clock::now();
                int timeout = 0;
                if (deadline > now) {
                    const auto ms = std::chrono::ceil<std::chrono::milliseconds>(
                        deadline - now
                    ).count();

                    timeout = ms > std::numeric_limits<int>::max() ? std::numeric_limits<int>::max() : static_cast<int>(ms);
                }

                pump(timeout);

                if (closed_) {
                    return false;
                }

                if (std::chrono::steady_clock::now() >= deadline) {
                    return true;
                }
            }

            return false;
        }

        void finish() {
            if (closed_) {
                return;
            }

            if (::shutdown(fd_, SHUT_WR) == -1 && errno != ENOTCONN) {
                const int error = errno;
                throw std::system_error(
                    error, std::generic_category(), "OE shutdown"
                );
            }

            while (!closed_) {
                pump(-1);
            }
        }
    private:
        void pump(int timeout) {
            pollfd socket{fd_, POLLIN, 0};
            const int ready = ::poll(&socket, 1, timeout);

            if (ready == -1) {
                const int error = errno;
                if (error == EINTR) {
                    return;
                }
                throw std::system_error(error, std::generic_category(), "OE response poll");
            }

            if (ready == 0) {
                return;
            }
            if (socket.revents & POLLNVAL) {
                throw std::runtime_error("Invalid OE response socket");
            }
            if (!(socket.revents & (POLLIN | POLLHUP | POLLERR))) {
                return;
            }

            std::array<std::byte, 4096> bytes{};
            ssize_t received;

            do {
                received = ::recv(
                    fd_, bytes.data(), bytes.size(), MSG_DONTWAIT
                );
            } while (received == -1 && errno == EINTR);

            if (received == -1) {
                const int error = errno;

                if ((error == EAGAIN || error == EWOULDBLOCK) && !(socket.revents & POLLERR)) {
                    return;
                }

                throw std::system_error(error, std::generic_category(), "OE response recv");
            }

            if (received == 0) {
                if (decoder_.finish() != CodecError::NONE) {
                    throw std::runtime_error("Incomplete OE response at EOF");
                }
                closed_ = true;
                return;
            }

            auto result = decoder_.feed(
                std::span<const std::byte>{
                    bytes.data(), static_cast<std::size_t>(received)
                }
            );

            for (const auto& message : result.messages) {
                if (const auto* control = std::get_if<SessionControl>(&message)) {
                    const char* state = "OPEN";
                    switch (control->state) {
                        case SessionState::OPEN:  state = "OPEN";  break;
                        case SessionState::HALT:  state = "HALT";  break;
                        case SessionState::CLOSE: state = "CLOSE"; break;
                    }

                    std::cout << "[SESSION] state=" << state
                            << " ts_ns=" << control->ts_ns << '\n';
                    std::cout.flush();

                    if (!std::cout) {
                        throw std::runtime_error("Cannot print OE response");
                    }

                    if (control->state == SessionState::CLOSE) {
                        closed_ = true;
                    }
                    continue;
                }

                if (const auto* heartbeat = std::get_if<Heartbeat>(&message)) {
                    std::cout << "[HEARTBEAT] ts_ns=" << heartbeat->ts_ns << '\n';
                    std::cout.flush();

                    if (!std::cout) {
                        throw std::runtime_error("Cannot print OE response");
                    }
                    continue;
                }

                const auto* response = std::get_if<OrderResponse>(&message);
                if (!response) {
                    throw std::runtime_error("Expected OrderResponse, Heartbeat or SessionControl response");
                }

                std::string_view symbol{response->symbol, kSymbolSize};
                symbol = symbol.substr(0, symbol.find('\0'));

                std::cout << "[ORDER_RESPONSE] order_id=" << response->order_id
                    << " client_order_id=" << response->client_order_id
                    << " symbol=" << symbol
                    << " status=" << static_cast<char>(response->status)
                    << " side=" << static_cast<char>(response->side)
                    << " qty=" << response->qty
                    << " limit_px_x10000=" << response->limit_px
                    << " ts_ns=" << response->ts_ns << '\n';

                std::cout.flush();
                if (!std::cout) {
                    throw::std::runtime_error("Cannot print OE response");
                }
            }

            if (result.error != CodecError::NONE) {
                throw std::runtime_error("Invalid OE response");
            }
        }

        int fd_;
        StreamDecoder decoder_;
        bool closed_{};
    };
}

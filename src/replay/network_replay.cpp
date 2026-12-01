#include "slipstream/replay/network_replay.hpp"
#include "slipstream/replay/replay.hpp"
#include "slipstream/transport/tcp_socket.hpp"
#include "tcp_response_reader.hpp"
#include "slipstream/transport/udp_multicast.hpp"

#include <span>
#include <cerrno>
#include <charconv>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <fstream>
#include <iostream>
#include <limits>
#include <ostream>
#include <stdexcept>
#include <streambuf>
#include <string>
#include <string_view>
#include <system_error>

#include <sys/socket.h>

namespace slipstream::replay {
    namespace {
        std::uint64_t parseUnsigned(std::string_view text, const char* name) {
            std::uint64_t value{};

            const auto result = std::from_chars(
                text.data(), text.data() + text.size(), value
            );

            if (result.ec != std::errc{} || result.ptr != text.data() + text.size()) {
                throw std::runtime_error(std::string{"Invalid "} + name);
            }

            return value;
        }

        class SocketBuffer final : public std::streambuf {
        public:
            explicit SocketBuffer(int fd) : fd_(fd) {}
        protected:
            std::streamsize xsputn(const char* data, std::streamsize count) override {
                std::streamsize sent{0};

                while (sent < count) {
                    const auto result = ::send(
                        fd_,
                        data + sent,
                        static_cast<std::size_t>(count - sent),
                        MSG_NOSIGNAL
                    );

                    if (result > 0) {
                        sent += result;
                        continue;
                    }

                    if (result == -1) {
                        const int error = errno;
                        if (error == EINTR) {
                            continue;
                        }

                        throw std::system_error(error, std::generic_category(), "TCP send");
                    }

                    throw std::runtime_error("TCP send made no progress");
                }

                return sent;
            }
            int sync() override {
                return 0;
            }
        private:
            int fd_;
        };

        class DatagramBuffer final : public std::streambuf {
        public:
            explicit DatagramBuffer(int fd) : fd_(fd) {}

        protected:
            std::streamsize xsputn(
                const char* data, std::streamsize count
            ) override {
                if (count != static_cast<std::streamsize>(kQuoteWireSize)) {
                    throw std::runtime_error(
                        "UDP replay expects one complete Quote per write"
                    );
                }
                if (sequence_ == std::numeric_limits<std::uint64_t>::max()) {
                    throw std::runtime_error("UDP sequence exhausted");
                }

                slipstream::transport::sendUdpQuote(
                    fd_,
                    sequence_ + 1,
                    std::span<const std::byte>{
                        reinterpret_cast<const std::byte*>(data),
                        static_cast<std::size_t>(count)
                    }
                );

                ++sequence_;
                return count;
            }

            int sync() override {
                return 0;
            }

        private:
            int fd_;
            std::uint64_t sequence_{};
        };
    }

    static int runNetworkReplay(int argc, char* argv[], MessageType selection, bool udp) {
        try {
            const bool valid_arguments = udp
                ? (argc == 9 &&
                std::string_view{argv[5]} == "--interface" &&
                std::string_view{argv[7]} == "--start-at-ns")
                : (argc == 7 &&
                std::string_view{argv[5]} == "--start-at-ns");

            if (!valid_arguments) {
                throw std::runtime_error(udp
                    ? "Usage: md_client <input.csv> --udp-multicast <group> <port> "
                    "--interface <IPv4> --start-at-ns <unix-ns>"
                    : "Usage: <client> <input.csv> --tcp <host> <port> "
                    "--start-at-ns <unix-ns>");
            }

            if (std::string_view{argv[3]}.empty()) {
                throw std::runtime_error("Host must not be empty");
            }

            const auto port = parseUnsigned(argv[4], "port");
            if (port == 0 || port > 65535) {
                throw std::runtime_error("Port must be in 1-65535");
            }

            const auto start_ns = parseUnsigned(argv[udp ? 8 : 6], "start time");

            std::ifstream input{argv[1]};
            if (!input) {
                throw std::runtime_error(
                    std::string{"Cannot open "} + argv[1]
                );
            }

            const auto rows = readCsvRows(input);
            const auto offsets = replayOffsetsNs(rows);
            const auto last_offset = offsets.empty() ? 0 : offsets.back();

            constexpr auto max_ns = static_cast<std::uint64_t>(
                std::numeric_limits<std::int64_t>::max()
            );

            if (start_ns > max_ns || last_offset > max_ns - start_ns) {
                throw std::runtime_error(
                    "Replay timestamps exceed the supported clock range"
                );
            }

            using Clock = std::chrono::system_clock;
            const auto start = Clock::time_point{
                std::chrono::duration_cast<Clock::duration>(
                    std::chrono::nanoseconds{
                        static_cast<std::int64_t>(start_ns)
                    }
                )
            };

            auto connection = udp
                ? slipstream::transport::makeMulticastSender(
                    argv[3], static_cast<std::uint16_t>(port), argv[6])
                : slipstream::transport::connectTcp(argv[3], static_cast<std::uint16_t>(port));

            if (Clock::now() >= start) {
                throw std::runtime_error(
                    "Replay start has passed; choose a later shared timestamp"
                );
            }

            SocketBuffer tcp_buffer{connection.get()};
            DatagramBuffer udp_buffer{connection.get()};
            std::ostream output{
                udp ? static_cast<std::streambuf*>(&udp_buffer)
                    : static_cast<std::streambuf*>(&tcp_buffer)
            };
            output.exceptions(std::ios::badbit | std::ios::failbit);

            std::size_t emitted{};

            if (selection == MessageType::TRADE) {
                TcpResponseReader responses{connection.get()};

                emitted = replayRows(
                    rows, selection, output, start, true,
                    [&responses](std::chrono::steady_clock::time_point deadline) {
                        return responses.waitUntil(deadline);
                    }
                );

                responses.finish();
            } else {
                emitted = replayRows(rows, selection, output, start, true);
            }

            std::cerr << "Sent " << emitted
                << (udp ? " UDP datagrams" : " TCP frames") << '\n';
            return 0;
        } catch (const std::exception& error) {
            std::cerr << argv[0] << ":" << error.what() << '\n';
            return 1;
        }
    }

    int runTcpReplay(int argc, char* argv[], MessageType selection) {
        return runNetworkReplay(argc, argv, selection, false);
    }

    int runUdpReplay(int argc, char* argv[]) {
        return runNetworkReplay(argc, argv, MessageType::QUOTE, true);
    }
}
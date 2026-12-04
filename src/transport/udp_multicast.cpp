#include "slipstream/transport/udp_multicast.hpp"

#include <algorithm>
#include <array>
#include <cerrno>
#include <stdexcept>
#include <system_error>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>

namespace slipstream::transport {
    namespace {
        [[noreturn]] void socketError(const char* operation) {
            const int error = errno;
            throw std::system_error(
                error, std::generic_category(), operation
            );
        }

        in_addr parseIpv4(const std::string& text) {
            in_addr address{};
            if (::inet_pton(AF_INET, text.c_str(), &address) != 1) {
                throw std::runtime_error("Invalid IPv4 address: " + text);
            }
            return address;
        }

        in_addr multicastAddress(const std::string& text) {
            const auto address = parseIpv4(text);
            if ((ntohl(address.s_addr) & 0xf0000000U) != 0xe0000000U) {
                throw std::runtime_error("Not a multicast group: " + text);
            }
            return address;
        }

        in_addr interfaceAddress(const std::string& text) {
            const auto address = parseIpv4(text);
            if (address.s_addr == htonl(INADDR_ANY)) {
                throw std::runtime_error(
                    "Specify a local interface address, not 0.0.0.0"
                );
            }
            return address;
        }

        UniqueFd makeSocket() {
            UniqueFd socket{::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP)};
            if (socket.get() == -1) {
                socketError("UDP socket");
            }
            return socket;
        }

        template<class T>
        void ipOption(int fd, int option, const T& value, const char* name) {
            if (::setsockopt(
                    fd, IPPROTO_IP, option, &value, sizeof(value)) == -1) {
                socketError(name);
            }
        }
    }

    UniqueFd makeMulticastReceiver(const std::string& group, std::uint16_t port, const std::string& interface) {
        const ip_mreq membership{
            multicastAddress(group),
            interfaceAddress(interface)
        };

        auto socket = makeSocket();

        // Receive multicast only for groups explicitly joined by this socket.
        ipOption(socket.get(), IP_MULTICAST_ALL, 0, "IP_MULTICAST_ALL");

        sockaddr_in local{};
        local.sin_family = AF_INET;
        local.sin_port = htons(port);
        local.sin_addr.s_addr = htonl(INADDR_ANY);

        if (::bind(socket.get(), reinterpret_cast<const sockaddr*>(&local),
                   sizeof(local)) == -1) {
            socketError("UDP bind");
        }

        ipOption(
            socket.get(), IP_ADD_MEMBERSHIP,
            membership, "IP_ADD_MEMBERSHIP"
        );
        return socket;
    }

    UniqueFd makeMulticastSender(const std::string& group, std::uint16_t port, const std::string& interface) {
        const auto group_address = multicastAddress(group);
        const auto interface_address = interfaceAddress(interface);
        auto socket = makeSocket();

        ipOption(
            socket.get(), IP_MULTICAST_IF,
            interface_address, "IP_MULTICAST_IF"
        );
        ipOption(socket.get(), IP_MULTICAST_TTL, 1, "IP_MULTICAST_TTL");
        ipOption(socket.get(), IP_MULTICAST_LOOP, 1, "IP_MULTICAST_LOOP");

        sockaddr_in destination{};
        destination.sin_family = AF_INET;
        destination.sin_port = htons(port);
        destination.sin_addr = group_address;

        // For UDP, connect sets the destination; it performs no handshake.
        if (::connect(socket.get(),
                      reinterpret_cast<const sockaddr*>(&destination),
                      sizeof(destination)) == -1) {
            socketError("UDP connect");
        }

        return socket;
    }

    void sendUdpMarketData(int fd, std::uint64_t sequence, std::span<const std::byte> frame) {
        if (sequence == 0 || frame.size() != kMarketDataWireSize) {
            throw std::runtime_error("Invalid UDP MarketData envelope");
        }

        std::array<std::byte, kUdpMarketDataBytes> packet{};
        for (std::size_t i = 0; i < kUdpSequenceBytes; ++i) {
            packet[i] = static_cast<std::byte>(
                (sequence >> (8 * i)) & 0xffU
            );
        }
        std::copy(frame.begin(), frame.end(),
                  packet.begin() + kUdpSequenceBytes);

        ssize_t sent;
        do {
            sent = ::send(
                fd, packet.data(), packet.size(),
                MSG_DONTWAIT | MSG_NOSIGNAL
            );
        } while (sent == -1 && errno == EINTR);

        if (sent == -1) {
            socketError("UDP send");
        }
        if (sent != static_cast<ssize_t>(packet.size())) {
            throw std::runtime_error("Incomplete UDP datagram send");
        }
    }

    SequencedMarketData decodeUdpMarketData(std::span<const std::byte> packet) {
        if (packet.size() != kUdpMarketDataBytes) {
            throw std::runtime_error("Invalid UDP datagram size");
        }

        std::uint64_t sequence{};
        for (std::size_t i = 0; i < kUdpSequenceBytes; ++i) {
            sequence |= static_cast<std::uint64_t>(
                std::to_integer<unsigned char>(packet[i])
            ) << (8 * i);
        }

        const auto decoded = decodeOne(packet.subspan(kUdpSequenceBytes));
        if (sequence == 0 ||
            decoded.status != DecodeStatus::COMPLETE ||
            decoded.error != CodecError::NONE ||
            decoded.bytes_consumed != kMarketDataWireSize ||
            !decoded.message) {
            throw std::runtime_error("Invalid UDP MarketData frame");
        }

        const auto* market_data = std::get_if<MarketData>(&*decoded.message);
        if (!market_data) {
            throw std::runtime_error("Expected MarketData in UDP datagram");
        }

        return {sequence, *market_data};
    }
}
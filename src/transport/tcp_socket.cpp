#include "slipstream/transport/tcp_socket.hpp"

#include <cerrno>
#include <system_error>
#include <netinet/in.h>
#include <sys/socket.h>
#include <memory>
#include <netdb.h>
#include <stdexcept>
#include <string>

namespace slipstream::transport {
    UniqueFd connectTcp(const char* host, std::uint16_t port) {
        addrinfo hints{};
        hints.ai_family = AF_INET;
        hints.ai_socktype = SOCK_STREAM;
        hints.ai_protocol = IPPROTO_TCP;
        hints.ai_flags = AI_NUMERICSERV;

        const auto service = std::to_string(port);
        addrinfo* raw = nullptr;

        const int result = ::getaddrinfo(host, service.c_str(), &hints, &raw);

        if (result != 0) {
            if (result == EAI_SYSTEM) {
                const int error = errno;
                throw std::system_error(
                    error, std::generic_category(), "getaddrinfo"
                );
            }

            throw std::runtime_error(std::string("getaddrinfo: ") + ::gai_strerror(result));
        }

        std::unique_ptr<addrinfo, decltype(&::freeaddrinfo)> addresses {
            raw, &::freeaddrinfo
        };

        int last_error = EADDRNOTAVAIL;

        for (auto* address = addresses.get(); address != nullptr; address = address->ai_next) {
            UniqueFd connection {
                ::socket(
                    address->ai_family,
                    address->ai_socktype,
                    address->ai_protocol
                )
            };

            if (connection.get() == -1) {
                last_error = errno;
                continue;
            }

            if (::connect(connection.get(), address->ai_addr,
                address->ai_addrlen) == 0) {
                return connection;
            }

            last_error = errno;
        }

        throw std::system_error(last_error, std::generic_category(), "TCP connect");
    }

    UniqueFd createTcpSocket() {
        const int fd = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);

        if (fd == -1) {
            const int error = errno;
            throw std::system_error(error, std::generic_category(), "socket");
        }

        return UniqueFd{fd};
    }

    void bindTcpSocket(const UniqueFd& socket, const EndpointConfig& endpoint) {
        addrinfo hints{};
        hints.ai_family = AF_INET;
        hints.ai_socktype = SOCK_STREAM;
        hints.ai_protocol = IPPROTO_TCP;
        hints.ai_flags = AI_NUMERICSERV;

        const std::string service = std::to_string(endpoint.port);
        addrinfo* raw = nullptr;

        const int result = ::getaddrinfo(endpoint.host.c_str(), service.c_str(), &hints, &raw);

        if (result != 0) {
            if (result == EAI_SYSTEM) {
                const int error = errno;
                throw std::system_error(error, std::generic_category(), "getaddrinfo");
            }

            throw std::runtime_error(std::string{"getaddrinfo: "} + ::gai_strerror(result));
        }

        std::unique_ptr<addrinfo, decltype(&::freeaddrinfo)> addresses{raw, &::freeaddrinfo};

        int lastError = EADDRNOTAVAIL;

        for (auto* address = addresses.get(); address != nullptr; address = address->ai_next) {
            if (::bind(socket.get(), address->ai_addr, address->ai_addrlen) == 0) {
                return;
            }
            lastError = errno;
        }

        throw std::system_error(lastError, std::generic_category(), "bind");
    }

    void listenTcpSocket(const UniqueFd& socket) {
        constexpr int backlog{1};

        if (::listen(socket.get(), backlog) == -1) {
            const int error = errno;
            throw std::system_error(error, std::generic_category(), "listen");
        }
    }

    UniqueFd acceptTcpClient(const UniqueFd& listener) {
        for (;;) {
            const int fd = ::accept(listener.get(), nullptr, nullptr);

            if (fd >= 0) {
                return UniqueFd{fd};
            }

            const int error = errno;
            if (error == EINTR) {
                continue;
            }

            throw std::system_error(error, std::generic_category(), "accept");
        }
    }
}
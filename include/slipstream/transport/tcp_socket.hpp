#pragma once

#include "slipstream/transport/unique_fd.hpp"
#include "slipstream/transport/endpoint.hpp"

namespace slipstream::transport {
    [[nodiscard]] UniqueFd connectTcp(const char* host, std::uint16_t port);

    [[nodiscard]] UniqueFd createTcpSocket();

    void bindTcpSocket(const UniqueFd& socket, const EndpointConfig& endpoint);

    void listenTcpSocket(const UniqueFd& socket);

    [[nodiscard]] UniqueFd acceptTcpClient(const UniqueFd& listener);
}
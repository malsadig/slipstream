#pragma once

#include <cstdint>
#include <string>

namespace slipstream::transport {
    struct EndpointConfig {
        std::string host;
        std::uint16_t port{};
    };
}

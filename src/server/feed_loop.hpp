#pragma once

#include "slipstream/transport/unique_fd.hpp"
#include "trading/response_sink.hpp"

namespace slipstream::server {
    class OrderGateway;

    void runFeeds(const transport::UniqueFd& md, const transport::UniqueFd& oe,
        OrderGateway& gateway, int failure_fd, IResponseSink& responses, bool udp_md);
}

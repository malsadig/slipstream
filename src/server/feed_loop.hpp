#pragma once

#include "slipstream/transport/unique_fd.hpp"
#include "trading/order_sink.hpp"

namespace slipstream::server {
    class L1Handler;

    void runFeeds(const transport::UniqueFd& md, const transport::UniqueFd& oe,
        L1Handler& handler, int failure_fd, IOrderSink& orders, bool udp_md);
}

#pragma once

#include "message_handler.hpp"
#include "slipstream/transport/unique_fd.hpp"
#include "trading/order_sink.hpp"

namespace slipstream::server {
    void runFeeds(const transport::UniqueFd& md, const transport::UniqueFd& oe,
        IMessageHandler& handler, int failure_fd, IOrderSink& orders, bool udp_md);
}
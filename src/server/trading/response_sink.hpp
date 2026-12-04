#pragma once

#include "slipstream/messages.hpp"

namespace slipstream::server {
    class IResponseSink {
    public:
        virtual ~IResponseSink() = default;
        virtual void send(OrderResponse response) = 0;
        virtual void send(SessionControl control) = 0;
        virtual void send(Heartbeat heartbeat) = 0;
    };
}
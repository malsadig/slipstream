#pragma once

#include "reporting/report_snapshot.hpp"

namespace slipstream::server {
    class IReportSink {
    public:
        virtual ~IReportSink() = default;

        virtual void publish(const ReportSnapshot& report) = 0;
    };
}

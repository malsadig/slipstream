#include "message_handler.hpp"
#include "config.hpp"
#include "slipstream/transport/unique_fd.hpp"
#include "slipstream/transport/tcp_socket.hpp"
#include "trading/l1_handler.hpp"
#include "feed_loop.hpp"
#include "reporting/async_reporter.hpp"
#include "trading/decision_engine.hpp"
#include "tcp_order_sink.hpp"
#include "reporting/execution_report.hpp"
#include "reporting/latency_samples.hpp"
#include "slipstream/transport/udp_multicast.hpp"

#include <cerrno>
#include <stdexcept>
#include <signal.h>

#include <system_error>
#include <cstdlib>
#include <iostream>
#include <string_view>
#include <exception>

int main(int argc, char* argv[]) {
    std::cerr.tie(nullptr);

    using namespace slipstream::server;
    namespace transport = slipstream::transport;

    auto config = parseConfig(argc, argv);

    if (config) {
        std::string_view symbol {
            config->symbol,
            sizeof(config->symbol)
        };
        symbol = symbol.substr(0, symbol.find('\0'));

        std::cerr << "Symbol parsed: " << symbol << '\n';
        std::cerr << "Window (ns): " << config->vwap_window_ns << '\n';
        std::cerr << "VWAP capacity: " << config->vwap_capacity << '\n';
        std::cerr << "Report capacity: " << config->report_capacity << '\n';
        std::cerr << "MD endpoint: " << config->md.host << ':' << config->md.port << '\n';
        std::cerr << "OE endpoint: " << config->oe.host << ':' << config->oe.port << '\n';
        
        try {
            struct sigaction action{};
            action.sa_handler = SIG_IGN;
            ::sigemptyset(&action.sa_mask);

            if (::sigaction(SIGPIPE, &action, nullptr) == -1) {
                const int error = errno;
                throw std::system_error(
                    error, std::generic_category(), "sigaction(SIGPIPE)"
                );
            }

            DecisionEngine decisions{
                    config->max_quantity,
                    config->band_bps_x10000,
                    config->participation_cap_x10000
                };

            LatencySamples latencies{config->latency_capacity};

            AsyncReporter reporter{config->report_capacity, std::cout};
            std::exception_ptr processing_error;

            try {
                const bool udp_md = config->transport == Transport::UDP_MULTICAST;

                transport::UniqueFd mdListener;
                transport::UniqueFd mdConnection;

                if (udp_md) {
                    mdConnection = transport::makeMulticastReceiver(
                        config->md.host, config->md.port, config->md_interface
                    );
                } else {
                    mdListener = transport::createTcpSocket();
                    transport::bindTcpSocket(mdListener, config->md);
                    transport::listenTcpSocket(mdListener);
                }

                auto oeListener = transport::createTcpSocket();
                transport::bindTcpSocket(oeListener, config->oe);
                transport::listenTcpSocket(oeListener);

                // Both MD setup and OE listening have succeeded before readiness.
                if (udp_md) {
                    std::cerr << "MD multicast ready; waiting for OE...\n";
                } else {
                    std::cerr << "MD listening on "
                        << config->md.host << ':' << config->md.port << '\n'
                        << "OE listening on "
                        << config->oe.host << ':' << config->oe.port << '\n'
                        << "Waiting for both clients...\n";

                    mdConnection = transport::acceptTcpClient(mdListener);
                    std::cerr << "MD accepted (fd=" << mdConnection.get() << ")\n";
                }

                auto oeConnection = transport::acceptTcpClient(oeListener);
                std::cerr << "OE accepted (fd=" << oeConnection.get() << ")\n";

                TcpOrderSink orders{oeConnection.get()};

                L1Handler handler{
                    symbol,
                    config->vwap_window_ns,
                    config->vwap_capacity,
                    &reporter,
                    &decisions,
                    &orders,
                    &latencies
                };

                runFeeds(
                    mdConnection, oeConnection,
                    handler, reporter.failureFd(), orders, udp_md
                );
            } catch (...) {
                processing_error = std::current_exception();
            }

            const bool output_ok = reporter.finish();

            if (processing_error) {
                std::rethrow_exception(processing_error);
            }

            if (!output_ok) {
                throw std::runtime_error("Report printer failed");
            }

            const auto latency_summary = latencies.summarize();

            printExecutionReport(
                std::cout,
                symbol,
                decisions,
                config->participation_cap_x10000,
                latency_summary
            );

            std::cerr << "Feeds ended cleanly." << '\n';
            return EXIT_SUCCESS;
        } catch (const std::exception& error) {
            std::cerr << "Server failed: " << error.what() << '\n';
            return EXIT_FAILURE;
        }
    }

    switch (config.error()) {
        case ConfigError::InvalidConfigCount:
            std::cerr << "Usage: slipstream --symbol <symbol> "
                "--vwap-window-ms <positive integer> "
                "--max-quantity <positive integer> "
                "--band-bps <decimal> "
                "--participation-cap <decimal> "
                "--md-host <host> --md-port <port> "
                "--oe-host <host> --oe-port <port> "
                "--transport <tcp|udp-multicast> "
                "[--md-interface <local IPv4; required for udp-multicast>] "
                "[--vwap-capacity <entries>] "
                "[--report-capacity <entries>] "
                "[--latency-capacity <samples>]" << '\n';
            break;

        case ConfigError::InvalidOption:
            std::cerr << "Unknown or repeated option." << '\n';
            break;

        case ConfigError::SymbolParseError:
            std::cerr << "Symbol must contain 1 to 12 ASCII bytes" << '\n';
            break;
        case ConfigError::WindowParseError:
            std::cerr << "Window must be a positive integer in milliseconds "
                "that fits after conversion to nanoseconds." << '\n';
            break;
        case ConfigError::VwapCapacityParseError:
            std::cerr << "VWAP capacity must be a positive integer that fits in std::size_t." << '\n';
            break;
        case ConfigError::ReportCapacityParseError:
            std::cerr << "Report capacity must be a positive integer that fits in std::size_t." << '\n';
            break;
        case ConfigError::HostParseError:
            std::cerr << "Host/interface must not be empty.\n";
            break;
        case ConfigError::PortParseError:
            std::cerr << "Port must be an integer from 1 to 65535.\n";
            break;
        case ConfigError::TransportParseError:
            std::cerr << "Transport must be tcp or udp-multicast.\n";
            break;
        case ConfigError::MaxQuantityParseError:
            std::cerr << "Max quantity must be an integer from 1 to 4294967295.\n";
            break;
        case ConfigError::BandParseError:
            std::cerr << "Band must be an unsigned decimal from 0 to 10000 bps "
                "with at most 4 fractional digits.\n";
            break;
        case ConfigError::ParticipationCapParseError:
            std::cerr << "Participation cap must be an unsigned decimal from 0 to 1 "
                "with at most 4 fractional digits.\n";
            break;
        case ConfigError::LatencyCapacityParseError:
            std::cerr << "Latency capacity must be a positive integer "
                "that fits in std::size_t." << '\n';
            break;
            
    }

    return EXIT_FAILURE;
}

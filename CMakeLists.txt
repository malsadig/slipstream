cmake_minimum_required(VERSION 3.20)
project(Slipstream LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

add_compile_options(-Wall -Wextra -Wpedantic)

add_library(slipstream_codec STATIC
    src/codec/encode.cpp
    src/codec/decode.cpp
    src/codec/stream_decoder.cpp
)

target_include_directories(slipstream_codec PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")

add_library(slipstream_transport STATIC
    src/transport/tcp_socket.cpp
    src/transport/udp_multicast.cpp
)
target_link_libraries(slipstream_transport PUBLIC slipstream_codec)

find_package(Threads REQUIRED)

add_library(slipstream_server STATIC
    src/server/config.cpp
    src/server/feed_loop.cpp
)
target_include_directories(slipstream_server PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src/server")
target_link_libraries(slipstream_server PUBLIC slipstream_transport Threads::Threads)

add_executable(slipstream src/server/main.cpp)
target_link_libraries(slipstream PRIVATE slipstream_server)

add_executable(codec_tests
    tests/codec/test_main.cpp
    tests/codec/heartbeat_tests.cpp
    tests/codec/market_data_tests.cpp
    tests/codec/order_request_tests.cpp
    tests/codec/session_control_tests.cpp
    tests/codec/validation_tests.cpp
    tests/codec/stream_tests.cpp
    tests/codec/order_response_tests.cpp
)
target_link_libraries(codec_tests PRIVATE slipstream_codec)

add_library(slipstream_replay STATIC
    src/replay/csv.cpp
    src/replay/replay.cpp
    src/replay/network_replay.cpp
)

target_include_directories(slipstream_replay PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
)

add_executable(csv_tests
    tests/replay/csv_tests.cpp
)

target_link_libraries(csv_tests PRIVATE slipstream_replay)

add_executable(replay_tests tests/replay/replay_tests.cpp)
target_link_libraries(replay_tests PRIVATE slipstream_replay)

enable_testing()
add_test(NAME codec_tests COMMAND codec_tests)
add_test(NAME csv_tests COMMAND csv_tests)
add_test(NAME replay_tests COMMAND replay_tests)

target_link_libraries(slipstream_replay PUBLIC slipstream_codec PRIVATE slipstream_transport)

add_executable(md_client src/clients/md_client.cpp)
target_link_libraries(md_client PRIVATE slipstream_replay)

add_executable(oe_client src/clients/oe_client.cpp)
target_link_libraries(oe_client PRIVATE slipstream_replay)

add_executable(vwap_tests tests/server/vwap_tests.cpp)
target_link_libraries(vwap_tests PRIVATE slipstream_server)
add_test(NAME vwap_tests COMMAND vwap_tests)

add_executable(order_gateway_tests tests/server/order_gateway_tests.cpp)
target_link_libraries(order_gateway_tests PRIVATE slipstream_server)
add_test(NAME order_gateway_tests COMMAND order_gateway_tests)

add_executable(report_queue_tests tests/server/report_queue_tests.cpp)
target_link_libraries(report_queue_tests PRIVATE slipstream_server)
add_test(NAME report_queue_tests COMMAND report_queue_tests)
set_tests_properties(report_queue_tests PROPERTIES TIMEOUT 10)

add_executable(async_reporter_tests tests/server/async_reporter_tests.cpp)
target_link_libraries(async_reporter_tests PRIVATE slipstream_server)
add_test(NAME async_reporter_tests COMMAND async_reporter_tests)
set_tests_properties(async_reporter_tests PROPERTIES TIMEOUT 10)

#include "test_suites.hpp"

int main() {
    runHeartbeatTests();
    runMarketDataTests();
    runOrderRequestTests();
    runSessionControlTests();
    runValidationTests();
    runStreamTests();
    runOrderResponseTests();
}
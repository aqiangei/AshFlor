#include "test.h"
#include <exception>

int main() {
    std::set_terminate([] {
        std::fprintf(stderr, "Uncaught exception in test: %s\n",
                     testing::currentCase().c_str());
        if (const auto error = std::current_exception()) {
            try { std::rethrow_exception(error); }
            catch (const std::exception& e) { std::fprintf(stderr, "%s\n", e.what()); }
            catch (...) { std::fprintf(stderr, "Non-standard exception\n"); }
        }
        std::fflush(nullptr);
        std::abort();
    });
    return testing::runAll();
}

#include "options.h"
#include "test_helpers.h"

bool test_options_validation() {
    Options opt;
    opt.jobs = 0;
    TEST_ASSERT(throws_runtime_error([&] { opt.validate(); }), "validate() accepted jobs=0");

    opt.jobs = 1;
    opt.depth = -1;
    TEST_ASSERT(throws_runtime_error([&] { opt.validate(); }), "validate() accepted depth=-1");

    TEST_PASS("test_options_validation");
    return true;
}

int main() {
    return test_options_validation() ? 0 : 1;
}

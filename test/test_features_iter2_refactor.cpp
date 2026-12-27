#include "options.h"
#include "test_helpers.h"

bool test_options_validation() {
    Options opt;
    opt.jobs = 0; // Invalid
    bool caught = false;
    try {
        opt.validate();
    } catch (const std::exception& e) {
        caught = true;
    }
    if (!caught) {
        std::cerr << "FAIL: validate() accepted jobs=0" << std::endl;
        return false;
    }

    opt.jobs = 1;
    opt.depth = -1; // Invalid
    caught = false;
    try {
        opt.validate();
    } catch (...) {
        caught = true;
    }
    if (!caught) {
        std::cerr << "FAIL: validate() accepted depth=-1" << std::endl;
        return false;
    }

    TEST_PASS("test_options_validation");
    return true;
}

int main() {
    return test_options_validation() ? 0 : 1;
}

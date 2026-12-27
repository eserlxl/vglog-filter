#include "time_utils.h"
#include "test_helpers.h"
#include <cassert>
#include <iostream>

void test_timestamp_safe() {
    using namespace time_utils;
    
    // Test valid
    auto res = timestampToMsSafe("01:00:00.000");
    assert(res.has_value());
    // 1h = 3600000ms
    assert(*res == 3600000);

    // Test invalid
    auto fail = timestampToMsSafe("invalid");
    assert(!fail.has_value());

    // Test partial
    // "HH:MM:SS" -> valid
    auto res2 = timestampToMsSafe("00:00:10");
    assert(res2.has_value());
    assert(*res2 == 10000);

    // Decimal fractions of a second
    assert(timestampToMsSafe("00:00:01.5") == 1500);
    assert(timestampToMsSafe("00:00:01.05") == 1050);
    assert(timestampToMsSafe("00:00:01.1234") == 1123);
    assert(timestampToMsSafe("00:01.5") == 1500);
    assert(timestampToMsSafe("00:00:00:01.200") == 1200);
    assert(timestampToMsSafe("00:00:01.1234567890") == 1123);
    assert(isBefore("00:00:00:01.200", "00:00:01.5"));
    assert(!isAfter("00:00:00:01.200", "00:00:01.5"));

    // Malformed timestamps
    assert(!timestampToMsSafe("00:00:01.5.7").has_value());
    assert(!timestampToMsSafe("00:00:-1").has_value());
    assert(!timestampToMsSafe("00:99:01").has_value());
    assert(!timestampToMsSafe("0:00:00:01:02").has_value());
    assert(!timestampToMsSafe("00:00:01.").has_value());
    assert(!timestampToMsSafe("00:00:01.5x").has_value());
    assert(!timestampToMsSafe("00:00:01.123x").has_value());
    assert(!timestampToMsSafe("00:00:60").has_value());
    assert(!timestampToMsSafe("60:00").has_value());
    assert(!timestampToMsSafe("99999999999999:00:00:00").has_value());
    assert(timestampToMsSafe("999999999:999999999:59:59.999") == 89999999913599999LL);
    assert(normalizeTimestamp("\x80" "00:00:01\x80") == "00:00:01");

    // Unreadable log timestamps are kept by isAfter/isBefore
    assert(!isAfter("00:99:01", "00:00:01.5"));
    assert(!isBefore("00:99:01", "00:00:01.5"));

    assert(isAfter("02:00:00", "01:00:00"));
    assert(!isAfter("01:00:00", "02:00:00"));
    
    // The comparison takes the time out of the text first.
    assert(isAfter("day 02:00:00", "day 01:00:00"));
    
    std::cout << "test_timestamp_safe passed\n";
}

int main() {
    test_timestamp_safe();
    return 0;
}

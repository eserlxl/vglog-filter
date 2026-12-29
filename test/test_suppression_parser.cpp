#include "../include/parsers/suppression_parser.h"
#include "log_filter.h"
#include "parsers/valgrind_parser.h"
#include "test_helpers.h"
#include <algorithm>
#include <sstream>

using Kind = SuppressionRule::Kind;
using LeakKind = SuppressionRule::LeakKind;
using FrameKind = SuppressionRule::FramePattern::Kind;

bool test_parse_content() {
    const std::string content = R"(
{
   <leak_suppression>
   Memcheck:Leak
   match-leak-kinds: definite, reachable
   fun:malloc

   # Calls in between vary by build.
   ...
   fun:my_allocator
}
{
   <ignore_addr>
   Helgrind, Memcheck:Addr4
   obj:/usr/lib/lib?.so*
   src:caller.c:10
}
{
   <ignore_param>
   Memcheck:Param
   write(buf)
   fun:_Z3usePi
}
    )";

    FilterConfig config;
    SuppressionParser::parseContent(content, config);

    TEST_ASSERT(config.suppressionRules.size() == 3, "Expected one rule per block");
    TEST_ASSERT(config.excludeFunctions.empty() && config.excludeTypes.empty(),
                "Suppressions must not affect independent exclusions");
    const auto& leak = config.suppressionRules[0];
    const std::vector<LeakKind> leakKinds{LeakKind::Definite, LeakKind::Reachable};
    TEST_ASSERT(leak.kind == Kind::Leak && leak.leakKinds == leakKinds, "Leak kinds");
    TEST_ASSERT(leak.frames.size() == 3 && leak.frames[0].kind == FrameKind::Function &&
                    leak.frames[0].text == "malloc" && leak.frames[1].kind == FrameKind::Ellipsis &&
                    leak.frames[2].text == "my_allocator", "Ordered leak frames");
    const auto& addr = config.suppressionRules[1];
    TEST_ASSERT(addr.kind == Kind::Addr && addr.size == 4, "Memcheck Addr4 in tool list");
    TEST_ASSERT(addr.frames.size() == 2 && addr.frames[0].kind == FrameKind::Object &&
                    addr.frames[0].text == "/usr/lib/lib?.so*" &&
                    addr.frames[1].kind == FrameKind::Source && addr.frames[1].text == "caller.c:10",
                "Object and source frames");
    const auto& param = config.suppressionRules[2];
    TEST_ASSERT(param.kind == Kind::Param && param.parameter == "write(buf)" &&
                    param.frames.size() == 1 && param.frames[0].text == "use(int*)",
                "Parameter and demangled function");
    return true;
}

bool test_invalid_rules() {
    const std::string content = R"(
{
   other_tool
   Helgrind:Unknown
   fun:f
}
{
   unknown_kind
   Memcheck:Addr100
   fun:f
}
{
   missing_frame
   Memcheck:Cond
   ...
}
{
   argument_without_parentheses
   Memcheck:FishyValue
   malloc
   fun:f
}
{
   argument_without_end
   Memcheck:FishyValue
   malloc(size
   fun:f
}
{
   missing_parameter
   Memcheck:Param
}
{
   unknown_leak_kind
   Memcheck:Leak
   match-leak-kinds: definite, sometimes
   fun:f
}
{
   leak_kinds_twice
   Memcheck:Leak
   match-leak-kinds: definite
   match-leak-kinds: reachable
   fun:f
}
{
   unknown_frame
   Memcheck:Cond
   fun:f
   at:f.c
}
{
   empty_fun
   Memcheck:Cond
   fun:
}
{
   name_only
}
{
   wrong_tool
   CoreError:Cond
   fun:f
}
{
   wrong_tool_of_a_descriptor
   Memcheck:FdNotClosed
   fun:f
}
{
   bad_all
   Memcheck:Leak
   match-leak-kinds: all,bad
   fun:f
}
    )";
    FilterConfig config;
    std::ostringstream warnings;
    auto* previous = std::cerr.rdbuf(warnings.rdbuf());
    SuppressionParser::parseContent(content, config);
    std::cerr.rdbuf(previous);
    const auto messages = warnings.str();
    TEST_ASSERT(config.suppressionRules.size() == 13 && !messages.contains("other_tool"),
                "Rules for other tools should be ignored silently");
    TEST_ASSERT(std::ranges::count(messages, '\n') == 13 && messages.contains("name_only") && messages.contains("unknown_kind") &&
                    messages.contains("missing_frame"), "Expected one warning per invalid rule");
    const auto entry = parsers::ValgrindParser().parseBlock(
        "==1== Conditional jump or move depends on uninitialised value(s)\n"
        "==1==    at 0x1: f (f.c:1)\n");
    TEST_ASSERT(LogFilter(config).shouldKeep(entry), "A faulty rule must not suppress the entry");
    return true;
}

bool test_match_kinds() {
    struct Case {
        std::string_view rule;
        std::string_view matching;
        std::string_view kept;
    };
    const Case cases[] = {
        {"Addr64", "Invalid read of size 64", "Invalid read of size 4"},
        {"Addr4", "Invalid write of size 4", "Invalid read of size 8"},
        {"Addr4", "Invalid read of size 4", "Invalid write of size 40"},
        {"Value16", "Use of uninitialised value of size 16", "Invalid read of size 16"},
        {"Value32", "Use of uninitialised value of size 32", "Invalid read of size 32"},
        {"Value1", "Use of uninitialised value of size 1", "Use of uninitialised value of size 16"},
        {"Param\nwrite(buf)", "Syscall param write(buf) points to uninitialised byte(s)",
         "Syscall param write(buflen) contains uninitialised byte(s)"},
        {"Param\nexit", "Syscall param exit contains uninitialised byte(s)",
         "Syscall param exit_group(status) contains uninitialised byte(s)"},
        {"Cond", "Conditional jump or move depends on uninitialised value(s)",
         "Jump to the invalid address stated on the next line"},
        {"Jump", "Jump to the invalid address stated on the next line", "Invalid read of size 4"},
        {"Free", "Invalid free() / delete / delete[] / realloc()", "Invalid write of size 4"},
        {"Free", "Mismatched free() / delete / delete []", "Mismatched new/delete size value: 4"},
        {"Overlap", "Source and destination overlap in memcpy(0x1, 0x2, 8)", "Invalid free()"},
        {"Leak\nmatch-leak-kinds: possible, reachable", "8 bytes in 1 blocks are still reachable",
         "8 bytes in 1 blocks are definitely lost"},
        {"Leak\nmatch-leak-kinds: indirect", "8 bytes in 1 blocks are indirectly lost",
         "8 bytes in 1 blocks are definitely lost"},
        {"Leak\nmatch-leak-kinds: all", "8 bytes in 1 blocks are indirectly lost", "Invalid free()"},
        {"Leak", "8 bytes in 1 blocks are still reachable",
         "Syscall param leak_buffer(buf) points to uninitialised byte(s)"},
    };
    const parsers::ValgrindParser parser;
    const auto entry = [&](std::string_view headline) {
        return parser.parseBlock(std::string("==1== ").append(headline) +
                                 "\n==1==    at 0x1: use(int*) (f.c:1)\n");
    };
    for (const auto& [rule, matching, kept] : cases) {
        FilterConfig config;
        SuppressionParser::parseContent(std::string("{\nrule\nMemcheck:").append(rule) +
                                        "\nfun:_Z3usePi\n}\n", config);
        const LogFilter filter(config);
        TEST_ASSERT(!filter.shouldKeep(entry(matching)), matching);
        TEST_ASSERT(filter.shouldKeep(entry(kept)), kept);
    }
    return true;
}

bool test_match_frames() {
    const auto entry = parsers::ValgrindParser().parseBlock(
        "==1== Invalid read of size 4\n"
        "==1==    at 0x1: use(int*) (f.c:10)\n");
    const auto kept = [&](std::string_view pattern) {
        FilterConfig config;
        SuppressionParser::parseContent(std::string("{\nrule\nMemcheck:Addr4\n").append(pattern) +
                                        "\n}\n", config);
        return LogFilter(config).shouldKeep(entry);
    };
    TEST_ASSERT(!kept("src:f.c:10") && kept("src:f.c:1"), "Source line must match exactly");
    TEST_ASSERT(kept("obj:f.c*"), "Object patterns must not match source locations");
    TEST_ASSERT(!kept("obj:*") && !kept("fun:*"), "A lone * stands for any frame");
    TEST_ASSERT(kept("fun:_Z3use*"), "Mangled function patterns cannot use wildcards");
    const auto match = [](std::string_view pattern, std::string_view frames) {
        FilterConfig config;
        SuppressionParser::parseContent(std::string("{\nrule\nMemcheck:Addr4\n").append(pattern) + "\n}\n", config);
        return !LogFilter(config).shouldKeep(parsers::ValgrindParser().parseBlock(
            std::string("==1== Invalid read of size 4\n").append(frames)));
    };
    TEST_ASSERT(!match("obj:/usr/lib/libfoo.so", "==1==    at 0x1: f (in /usr/lib/libbar.so)\n"), "Different object");
    TEST_ASSERT(!match("fun:f", "==1==    at 0x1: float (f.c:1)\n"), "Function name is exact");
    for (const auto& [name, expected] : {std::pair{"xabxbc", true}, {"xabc", false}})
        TEST_ASSERT(match("fun:*ab*bc", std::string("==1==    at 0x1: ") + name + " (f.c:1)\n") == expected, name);
    const std::string a = "==1==    at 0x1: a (f.c:1)\n", b = "==1==    by 0x2: b (f.c:2)\n";
    const std::string x = "==1==    by 0x3: x (f.c:3)\n";
    TEST_ASSERT(match("...\nfun:a\nfun:b", a + b) && match("...\nfun:a\nfun:b", x + a + b) &&
                    !match("...\nfun:a\nfun:b", a + x + b), "Ellipsis position");
    return true;
}

bool test_new_kinds() {
    struct Case {
        std::string_view rule;
        std::vector<std::string_view> headlines;
    };
    constexpr std::string_view unsafeZeroSize = "Unsafe allocation with size of zero is implementation-defined";
    const Case cases[] = {
        {"SizeMismatch", {"Mismatched new/delete size value: 12",
                          "Mismatched new[][/delete[] size value: 12"}}, // spelled like this by Valgrind
        {"AlignMismatch", {"Mismatched new/delete alignment alloc value: 32 dealloc value: 64",
                           "Mismatched new[]/delete[] alignment alloc value: 32 dealloc value: 64"}},
        {"BadSize", {"aligned_alloc() invalid size value: 0", unsafeZeroSize}},
        {"BadAlign", {"Invalid alignment value: 3 (should be power of 2)",
                      "Invalid size value: 17 alignment value: 16 (size should be a multiple of alignment)"}},
        {"ReallocZero", {"realloc() with size 0", "reallocarray() with size 0"}},
        {"FishyValue\nmalloc(size)",
         {"Argument 'size' of function malloc has a fishy (possibly negative) value: -8"}},
        {"FishyValue\ncalloc(nmemb)",
         {"Argument 'nmemb' of function calloc has a fishy (possibly negative) value: -8"}},
        {"FishyValue\ncalloc(size)",
         {"Argument 'size' of function calloc has a fishy (possibly negative) value: -8"}},
        {"Free", {"Mismatched free() / delete / delete []"}},
        {"User", {"Uninitialised byte(s) found during client check request",
                  "Unaddressable byte(s) found during client check request"}},
        {"Mempool", {"Illegal memory pool address"}},
        {"FdBadClose", {"File descriptor 3: /dev/null is already closed"}},
        {"FdBadUse", {"File descriptor 3 was closed already", "File descriptor -7 Invalid file descriptor"}},
        {"FdNotClosed", {"Open file descriptor 3: a.txt", "Open AF_UNIX socket 4: <unknown>"}},
        {"Value0", {"Conditional jump or move depends on uninitialised value(s)"}}, // the former name of Cond
    };
    const parsers::ValgrindParser parser;
    for (const auto& rule : cases) {
        FilterConfig config;
        const std::string tool = rule.rule.starts_with("Fd") ? "CoreError:" : "Memcheck:";
        SuppressionParser::parseContent(("{\nrule\n" + tool).append(rule.rule) + "\nfun:f\n}\n", config);
        const LogFilter filter(config);
        for (const auto& candidate : cases) {
            for (const auto headline : candidate.headlines) {
                const auto entry = parser.parseBlock(std::string("==1== ").append(headline) +
                                                     "\n==1==    at 0x1: f (f.c:1)\n");
                TEST_ASSERT(filter.shouldKeep(entry) == (&rule != &candidate), headline);
            }
        }
    }
    FilterConfig renamed; // Valgrind 3.26 gave BadSize another name and another text
    SuppressionParser::parseContent("{\nrule\nMemcheck:UnsafeZeroSize\nfun:f\n}\n", renamed);
    TEST_ASSERT(!LogFilter(renamed).shouldKeep(parser.parseBlock(
                    std::string("==1== ").append(unsafeZeroSize) + "\n==1==    at 0x1: f (f.c:1)\n")), "UnsafeZeroSize");
    return true;
}

int main() {
    return test_parse_content() && test_invalid_rules() && test_match_kinds() && test_match_frames() &&
                   test_new_kinds()
               ? 0 : 1;
}

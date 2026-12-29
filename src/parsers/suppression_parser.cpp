#include "parsers/suppression_parser.h"
#include "canonicalization.h"

#include <algorithm>
#include <cerrno>
#include <charconv>
#include <cstdlib>
#include <cstring>
#include <cxxabi.h>
#include <fstream>
#include <iostream>
#include <memory>
#include <ranges>
#include <span>
#include <stdexcept>

namespace {
using Kind = SuppressionRule::Kind;
using LeakKind = SuppressionRule::LeakKind;
using FramePattern = SuppressionRule::FramePattern;
using canonicalization::trim_view;

Kind parseKind(std::string_view text, int& size) {
    constexpr std::pair<std::string_view, Kind> kinds[] = {
        {"Leak", Kind::Leak}, {"Cond", Kind::Cond}, {"Value0", Kind::Cond}, {"Param", Kind::Param},
        {"Free", Kind::Free}, {"Overlap", Kind::Overlap}, {"Jump", Kind::Jump},
        {"SizeMismatch", Kind::SizeMismatch}, {"AlignMismatch", Kind::AlignMismatch},
        {"BadSize", Kind::BadSize}, {"UnsafeZeroSize", Kind::BadSize}, {"BadAlign", Kind::BadAlign},
        {"ReallocZero", Kind::ReallocZero}, {"FishyValue", Kind::FishyValue},
        {"User", Kind::User}, {"Mempool", Kind::Mempool},
        {"FdBadClose", Kind::FdBadClose}, {"FdBadUse", Kind::FdBadUse}, {"FdNotClosed", Kind::FdNotClosed},
    };
    for (const auto& [name, kind] : kinds) {
        if (text == name) return kind;
    }
    constexpr std::pair<std::string_view, Kind> sizedKinds[] = {
        {"Value", Kind::Value}, {"Addr", Kind::Addr},
    };
    for (const auto& [prefix, kind] : sizedKinds) {
        if (!text.starts_with(prefix)) continue;
        text.remove_prefix(prefix.size());
        const auto end = text.data() + text.size();
        const auto [ptr, ec] = std::from_chars(text.data(), end, size);
        if (ec == std::errc{} && ptr == end && size >= 1 && size <= 64) return kind;
        break;
    }
    return Kind::Unknown;
}

bool parseLeakKinds(std::string_view text, std::vector<LeakKind>& leakKinds) {
    constexpr std::pair<std::string_view, LeakKind> kinds[] = {
        {"definite", LeakKind::Definite}, {"indirect", LeakKind::Indirect},
        {"possible", LeakKind::Possible}, {"reachable", LeakKind::Reachable},
    };
    bool all = false;
    for (auto token : std::views::split(text, ',')) {
        const auto name = trim_view(std::string_view(token));
        if (name == "all") {
            all = true;
            continue;
        }
        const auto kind = std::ranges::find_if(kinds, [name](const auto& item) {
            return item.first == name;
        });
        if (kind == std::end(kinds)) return false;
        leakKinds.push_back(kind->second);
    }
    if (all) leakKinds.clear();
    return all || !leakKinds.empty();
}

bool parseRule(std::string_view kind, std::span<const std::string_view> lines,
               SuppressionRule& rule) {
    rule.kind = parseKind(kind, rule.size);
    if (rule.kind == Kind::Unknown) return false;
    if (rule.kind == Kind::Param || rule.kind == Kind::FishyValue) {
        if (lines.empty()) return false;
        rule.parameter = lines.front();
        if (rule.kind == Kind::FishyValue) { // "malloc(size)": kept as the headline writes it
            const auto open = rule.parameter.find('(');
            if (open == rule.parameter.npos || !rule.parameter.ends_with(')')) return false;
            rule.parameter = "Argument '" +
                             rule.parameter.substr(open + 1, rule.parameter.size() - open - 2) +
                             "' of function " + rule.parameter.substr(0, open) + " has a fishy ";
        }
        lines = lines.subspan(1);
    }

    constexpr std::string_view leakKindsPrefix = "match-leak-kinds:";
    bool hasFrame = false;
    bool hasLeakKinds = false;
    for (auto line : lines) {
        if (line.starts_with(leakKindsPrefix) && rule.kind == Kind::Leak && !hasLeakKinds) {
            if (!parseLeakKinds(line.substr(leakKindsPrefix.size()), rule.leakKinds)) return false;
            hasLeakKinds = true;
        } else if (line == "...") {
            rule.frames.push_back({FramePattern::Kind::Ellipsis, {}});
        } else {
            if (line.size() <= 4) return false;
            const auto pattern = trim_view(line.substr(4));
            if (pattern.empty()) return false;
            if (line.starts_with("fun:")) {
                FramePattern frame{FramePattern::Kind::Function, std::string(pattern)};
                if (pattern.starts_with("_Z") && pattern.find_first_of("*?") == pattern.npos) {
                    int status = 0;
                    std::unique_ptr<char, decltype(&std::free)> name(
                        abi::__cxa_demangle(frame.text.c_str(), nullptr, nullptr, &status), std::free);
                    if (name) {
                        frame.mangledName = std::move(frame.text);
                        frame.text = name.get();
                        frame.demangled = true;
                    }
                }
                rule.frames.push_back(std::move(frame));
            } else if (line.starts_with("obj:")) {
                rule.frames.push_back({FramePattern::Kind::Object, std::string(pattern)});
            } else if (line.starts_with("src:")) {
                rule.frames.push_back({FramePattern::Kind::Source, std::string(pattern)});
            } else {
                return false;
            }
            hasFrame = true;
        }
    }
    return hasFrame;
}

void addRule(std::span<const std::string_view> lines, FilterConfig& config, const std::string& place) {
    const auto header = lines.size() > 1 ? lines[1] : std::string_view{};
    const auto colon = header.find(':');
    bool memcheck = false;
    bool core = false; // the errors of --track-fds=yes
    if (colon != header.npos) {
        for (auto tool : std::views::split(header.substr(0, colon), ',')) {
            const auto name = trim_view(std::string_view(tool));
            memcheck |= name == "Memcheck";
            core |= name == "CoreError";
        }
        if (!memcheck && !core) return;
    }
    SuppressionRule rule;
    if (colon == header.npos ||
        !parseRule(trim_view(header.substr(colon + 1)), lines.subspan(2), rule) ||
        core != (rule.kind >= Kind::FdBadClose)) {
        rule.kind = Kind::Unknown;
        std::cerr << "Warning: Invalid suppression: "
                  << (lines.empty() ? "<unnamed>" : lines.front()) << place << '\n';
    }
    config.suppressionRules.push_back(std::move(rule));
}
} // namespace

void SuppressionParser::parseFile(const std::string& path, FilterConfig& config) {
    std::ifstream file(path);
    if (!file) throw std::runtime_error("Could not open suppression file: " + path + ": " + std::strerror(errno));

    std::string content;
    try {
        file.exceptions(std::ios::badbit);
        for (std::string line; std::getline(file, line);) {
            content.append(line).push_back('\n');
        }
    } catch (const std::ios_base::failure&) {
        throw std::runtime_error("Could not read suppression file: " + path + ": " + std::strerror(errno));
    }
    parseContent(content, config, path);
    config.suppressionFiles.push_back(path);
}

void SuppressionParser::parseContent(std::string_view content, FilterConfig& config,
                                     const std::string& name) {
    const auto place = [&name](size_t line) { return " (" + name + ":" + std::to_string(line) + ")"; };
    std::vector<std::string_view> block;
    size_t number = 0;
    size_t start = 0; // the line of the "{" of the open rule
    const auto warnOpen = [&] {
        if (start) std::cerr << "Warning: Suppression without '}'" << place(start) << '\n';
    };
    for (auto rawLine : std::views::split(content, '\n')) {
        ++number;
        const auto line = trim_view(std::string_view(rawLine));
        if (line.empty() || line.starts_with('#')) continue;
        if (line == "{") {
            warnOpen();
            block.clear();
            start = number;
        } else if (line == "}") {
            if (start) addRule(block, config, place(start));
            else std::cerr << "Warning: '}' without a suppression" << place(number) << '\n';
            start = 0;
        } else if (start) {
            block.push_back(line);
        }
    }
    warnOpen();
}

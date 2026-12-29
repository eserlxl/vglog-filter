// Copyright © 2026 Eser KUBALI <lxldev.contact@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#include "diff_engine.h"
#include "json_utils.h"
#include <ostream>
#include <string>
#include <unordered_map>
#include <unordered_set>

namespace {

// The signature of a sanitizer error keeps the numbers of "main a.c:LINE:COLUMN". That of a Valgrind error has none.
std::string withoutLineNumbers(const std::string& signature) {
    std::string text;
    for (const char c : signature) {
        for (int number = 0; c == '\n' && number < 2; ++number) {
            const auto colon = text.find_last_not_of("0123456789");
            if (colon != std::string::npos && text[colon] == ':') text.resize(colon);
        }
        text += c;
    }
    return text;
}

} // namespace

DiffResult DiffEngine::compare(const std::vector<LogEntry>& baseline,
                               const std::vector<LogEntry>& target) {
    DiffResult result;
    std::unordered_set<std::string> baselineSigs;
    
    for (const auto& entry : baseline) {
        baselineSigs.insert(entry.signature);
    }

    std::unordered_set<std::string> targetSigs;
    for (const auto& entry : target) {
        targetSigs.insert(entry.signature);
        if (baselineSigs.find(entry.signature) == baselineSigs.end()) {
            result.newErrors.push_back(entry);
        } else {
            ++result.commonCount;
        }
    }

    for (const auto& entry : baseline) {
        if (targetSigs.find(entry.signature) == targetSigs.end()) {
            result.fixedErrors.push_back(entry);
        }
    }

    // A change above an error moves it to another line. It is still the same error.
    std::unordered_map<std::string, long> left;
    for (const auto& entry : result.fixedErrors) ++left[withoutLineNumbers(entry.signature)];
    result.commonCount += std::erase_if(result.newErrors, [&left](const LogEntry& entry) {
        return left[withoutLineNumbers(entry.signature)]-- > 0;
    });
    std::erase_if(result.fixedErrors, [&left](const LogEntry& entry) {
        return left[withoutLineNumbers(entry.signature)]-- <= 0;
    });

    return result;
}

double DiffResult::regressionRate() const {
    const size_t baseline = fixedErrors.size() + commonCount;
    if (baseline == 0) return newErrors.empty() ? 0.0 : 100.0;
    return static_cast<double>(newErrors.size()) / static_cast<double>(baseline) * 100.0;
}

double DiffResult::fixRate() const {
    const size_t baseline = fixedErrors.size() + commonCount;
    return baseline == 0 ? 0.0 : static_cast<double>(fixedErrors.size()) / static_cast<double>(baseline) * 100.0;
}

void DiffEngine::writeDiffJson(const DiffResult& result, std::ostream& out) {
    out << "{\n";
    out << "  \"stats\": {\n";
    out << "    \"totalNew\": " << result.newErrors.size() << ",\n";
    out << "    \"totalFixed\": " << result.fixedErrors.size() << ",\n";
    out << "    \"totalCommon\": " << result.commonCount << ",\n";
    out << "    \"regressionRate\": " << result.regressionRate() << ",\n";
    out << "    \"fixRate\": " << result.fixRate() << "\n";
    out << "  },\n";
    
    auto writeEntries = [&](const char* key, const std::vector<LogEntry>& entries) {
        out << "  \"" << key << "\": [\n";
        for (size_t i = 0; i < entries.size(); ++i) {
            const auto& e = entries[i];
            out << "    {\n";
            out << "      \"type\": \"" << json_utils::escape_string(e.errorType) << "\",\n";
            if (e.pid != 0) out << "      \"pid\": " << e.pid << ",\n";
            if (const auto* frame = e.getPrimaryFrame()) {
                if (!frame->function.empty()) {
                    out << "      \"function\": \"" << json_utils::escape_string(frame->function) << "\",\n";
                }
                if (!frame->location.empty()) {
                    out << "      \"location\": \"" << json_utils::escape_string(frame->location) << "\",\n";
                }
            }
            out << "      \"signature\": \"" << json_utils::escape_string(e.signature) << "\"\n";
            out << "    }" << (i < entries.size() - 1 ? "," : "") << "\n";
        }
        out << "  ]\n"; // End array
    };

    writeEntries("newErrors", result.newErrors);
    out << ",\n";
    writeEntries("fixedErrors", result.fixedErrors);
    
    out << "}\n";
}

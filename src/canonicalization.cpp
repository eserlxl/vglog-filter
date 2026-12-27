// Copyright © 2025 Eser KUBALI <lxldev.contact@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later
//
// This file is part of vglog-filter and is licensed under
// the GNU General Public License v3.0 or later.
// See the LICENSE file in the project root for details.

#include "canonicalization.h"

#include <algorithm>
#include <cctype>
#include <string>
#include <string_view>

namespace canonicalization {

using Str     = std::string;
using StrView = std::string_view;

namespace {

// Safe wrappers for ctype (needed in implementation)
constexpr bool is_digit(char c) noexcept {
    return std::isdigit(static_cast<unsigned char>(c)) != 0;
}
constexpr bool is_xdigit(char c) noexcept {
    return std::isxdigit(static_cast<unsigned char>(c)) != 0;
}

// Simple string replacement functions to replace regex
Str replace_line_pattern(Str s) {
    // Replace :[0-9]+ with :LINE
    size_t pos = 0;
    while ((pos = s.find(':', pos)) != std::string::npos) {
        const size_t start = pos++;
        
        // Find end of digits
        size_t j = pos;
        while (j < s.size() && is_digit(s[j])) ++j;
        
        // Replace if we found digits
        if (j > pos) {
            s.replace(start, j - start, ":LINE");
            pos = start + 5; // Skip the replacement
        }
    }
    return s;
}

Str replace_array_pattern(Str s) {
    // Replace [0-9]+ with []
    size_t pos = 0;
    while ((pos = s.find('[', pos)) != std::string::npos) {
        const size_t start = pos++;
        
        // Find end of digits
        size_t j = pos;
        while (j < s.size() && is_digit(s[j])) ++j;
        
        // Check if next char is ']'
        if (j < s.size() && s[j] == ']') {
            s.replace(start, j - start + 1, "[]");
            pos = start + 2; // Skip the replacement
        }
    }
    return s;
}

Str replace_template_pattern(Str s) {
    constexpr StrView keyword = "operator";
    constexpr StrView symbols[] = {"<=>", "<<", ">>", "->", "()", "<", ">"};
    const auto is_name_char = [](unsigned char c) { return std::isalnum(c) || c == '_'; };

    Str out;
    out.reserve(s.size());
    size_t start = 0;
    size_t opening = 0;
    size_t depth = 0;
    size_t paren_depth = 0;
    size_t operator_end = 0;
    for (size_t pos = 0; pos < s.size();) {
        // Angles in an operator name aren't delimiters, even inside a template argument.
        if (s[pos] == 'o' && (pos == 0 || !is_name_char(static_cast<unsigned char>(s[pos - 1]))) &&
            s.compare(pos, keyword.size(), keyword) == 0) {
            pos += keyword.size();
            while (pos < s.size() && is_space(s[pos])) ++pos;
            for (StrView symbol : symbols) {
                if (s.compare(pos, symbol.size(), symbol) == 0) {
                    pos += symbol.size();
                    break;
                }
            }
            operator_end = pos;
            continue;
        }

        if (depth > 0 && s[pos] == '(') ++paren_depth;
        if (paren_depth > 0 && s[pos] == ')') --paren_depth;

        // A '<' immediately after ')' is a comparison unless it follows operator().
        if (paren_depth == 0 && s[pos] == '<' &&
            (pos == 0 || s[pos - 1] != ')' || pos == operator_end)) {
            if (depth == 0) opening = pos;
            ++depth;
        } else if (paren_depth == 0 && s[pos] == '>' && depth > 0 && --depth == 0) {
            // Defer copying until the outer list closes so an unfinished list stays intact.
            out.append(s, start, opening - start);
            out += "<T>";
            start = pos + 1;
        }
        ++pos;
    }
    out.append(s, start);
    return out;
}

Str replace_ws_pattern(Str s) {
    // Collapse runs of whitespace to a single space
    Str out;
    out.reserve(s.size());
    bool in_ws = false;
    for (char c : s) {
        if (is_space(c)) {
            if (!in_ws) {
                out.push_back(' ');
                in_ws = true;
            }
        } else {
            out.push_back(c);
            in_ws = false;
        }
    }
    return out;
}

} // namespace

Str replaceAddresses(Str text, StrView replacement) {
    const auto isNameChar = [](char c) { return std::isalnum(static_cast<unsigned char>(c)) || c == '_'; };
    for (size_t pos = text.find("0x"); pos != Str::npos; pos = text.find("0x", pos)) {
        size_t end = pos + 2;
        while (end < text.size() && is_xdigit(text[end])) ++end;
        const bool inName = (pos > 0 && isNameChar(text[pos - 1])) || (end < text.size() && isNameChar(text[end]));
        // A null pointer, or a member behind one, explains the error and is the same in every run.
        const bool nearNull = StrView(text).substr(0, pos).ends_with("ddress ") &&
                              std::min(text.find_first_not_of('0', pos + 2), end) + 3 >= end;
        if (end == pos + 2 || inName || nearNull) {
            pos = end;
        } else {
            text.replace(pos, end - pos, replacement);
            pos += replacement.size();
        }
    }
    return text;
}

Str canon(Str s) {
    // Apply canonicalization transformations in sequence using string matching
    s = replaceAddresses(std::move(s), "0xADDR");
    s = replace_line_pattern(std::move(s));
    s = replace_array_pattern(std::move(s));
    s = replace_template_pattern(std::move(s));
    s = replace_ws_pattern(std::move(s));
    
    // Return trimmed result
    return Str(trim_view(s));
}

Str canon(StrView s) {
    return canon(std::string{s});
}

} // namespace canonicalization

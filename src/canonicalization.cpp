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

// "[16]" becomes "[]" and "[u8; 16]" of Rust "[u8; N]".
Str replace_array_pattern(Str s) {
    for (size_t end = s.find(']'); end != Str::npos; end = s.find(']', end + 1)) {
        size_t start = end;
        while (start > 0 && is_digit(s[start - 1])) --start;
        if (start == end || start == 0) continue;
        if (s[start - 1] == '[') {
            s.erase(start, end - start);
            end = start;
        } else if (start > 1 && s[start - 1] == ' ' && s[start - 2] == ';') {
            s.replace(start, end - start, "N");
            end = start + 1;
        }
    }
    return s;
}

Str replace_template_pattern(Str s, int level = 0) {
    if (!s.contains('<')) return s;

    Str out;
    out.reserve(s.size());
    size_t start = 0;
    size_t opening = 0;
    size_t depth = 0;
    size_t paren_depth = 0;
    size_t operator_end = 0;
    for (size_t pos = 0; pos < s.size();) {
        // Angles in an operator name aren't delimiters, even inside a template argument.
        if (const size_t end = s[pos] == 'o' ? skip_operator(s, pos) : pos; end != pos) { // a call for each character costs time
            pos = operator_end = end;
            continue;
        }

        if (depth > 0 && s[pos] == '(') ++paren_depth;
        if (paren_depth > 0 && s[pos] == ')') --paren_depth;

        // A '<' immediately after ')' is a comparison unless it follows operator().
        if (paren_depth == 0 && s[pos] == '<' &&
            (pos == 0 || s[pos - 1] != ')' || pos == operator_end)) {
            if (depth == 0) opening = pos;
            ++depth;
        } else if (paren_depth == 0 && s[pos] == '>' && depth > 0 && s[pos - 1] != '-' && s.compare(pos + 1, 1, "=") != 0 && --depth == 0 &&
                   s.compare(pos + 1, 6, ":LINE)") != 0) { // "main (<stdin>:LINE)" names a file.
            // Defer copying until the outer list closes so an unfinished list stays intact.
            out.append(s, start, opening - start);
            // Rust names the type that has the function: "<app::Parser>::new", "<app::List<u8> as core::ops::drop::Drop>::drop" or
            // "app::parse::<impl app::Parser>::new". The limit is for a damaged or hostile log: each level needs a copy.
            const bool owner = level < 8 && s.compare(pos + 1, 2, "::") == 0 &&
                               (opening == 0 || s[opening - 1] == ' ' || (s[opening - 1] == ':' && s.compare(opening, 6, "<impl ") == 0));
            out += owner ? '<' + replace_template_pattern(s.substr(opening + 1, pos - opening - 1), level + 1) + '>' : "<T>";
            start = pos + 1;
        }
        ++pos;
    }
    out.append(s, start);
    return out;
}

void collapseWhitespace(Str& s) {
    size_t n = 0;
    bool space = false;
    for (char c : s) {
        if (is_space(c)) {
            space = n != 0;
        } else {
            if (space) s[n++] = ' ';
            s[n++] = c;
            space = false;
        }
    }
    s.resize(n);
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

size_t skip_operator(StrView text, size_t pos) {
    constexpr StrView keyword = "operator";
    constexpr StrView symbols[] = {"<=>", "<<", ">>", "->", "()", "<", ">", ","};
    const auto is_name_char = [](unsigned char c) { return std::isalnum(c) || c == '_'; };
    if (!text.substr(pos).starts_with(keyword) || (pos > 0 && is_name_char(static_cast<unsigned char>(text[pos - 1])))) return pos;
    pos += keyword.size();
    while (pos < text.size() && is_space(text[pos])) ++pos;
    for (StrView symbol : symbols) {
        if (text.substr(pos).starts_with(symbol)) return pos + symbol.size();
    }
    return pos;
}

Str canon(StrView text) {
    // Apply canonicalization transformations in sequence using string matching
    Str s = replaceAddresses(Str(text), "0xADDR");
    s = replace_line_pattern(std::move(s));
    s = replace_array_pattern(std::move(s));
    s = replace_template_pattern(std::move(s));
    collapseWhitespace(s);
    return s;
}

} // namespace canonicalization

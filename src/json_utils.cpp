#include "json_utils.h"

namespace json_utils {

namespace detail {

std::size_t utf8_multibyte_length(std::string_view text) {
  if (text.size() < 2) return 0;
  auto lead = static_cast<unsigned char>(text[0]);
  if (lead < 0xc2 || lead > 0xf4) return 0;

  std::size_t length = 2;
  if (lead >= 0xf0) {
    length = 4;
  } else if (lead >= 0xe0) {
    length = 3;
  }
  if (text.size() < length) return 0;

  // The second byte rules exclude overlong encodings, surrogates and values above U+10FFFF.
  auto second = static_cast<unsigned char>(text[1]);
  if (second < 0x80 || second > 0xbf ||
      (lead == 0xe0 && second < 0xa0) ||
      (lead == 0xed && second > 0x9f) ||
      (lead == 0xf0 && second < 0x90) ||
      (lead == 0xf4 && second > 0x8f)) {
    return 0;
  }
  for (std::size_t i = 2; i < length; ++i) {
    if ((static_cast<unsigned char>(text[i]) & 0xc0) != 0x80) return 0;
  }
  return length;
}

} // namespace detail

std::string escape_string(std::string_view s) {
  constexpr char hex[] = "0123456789abcdef";
  std::string out;
  out.reserve(s.size() + 8);
  std::size_t start = 0;
  for (std::size_t pos = 0; pos < s.size(); ++pos) {
    char c = s[pos];
    if (c >= ' ' && c <= '~' && c != '"' && c != '\\') continue;
    out.append(s.substr(start, pos - start));
    switch (c) {
      case '"':
        out += "\\\"";
        break;
      case '\\':
        out += "\\\\";
        break;
      case '\b':
        out += "\\b";
        break;
      case '\f':
        out += "\\f";
        break;
      case '\n':
        out += "\\n";
        break;
      case '\r':
        out += "\\r";
        break;
      case '\t':
        out += "\\t";
        break;
      default: {
        unsigned int codePoint = static_cast<unsigned char>(c);
        std::size_t length = 1;
        if (codePoint >= 0x80) {
          length = detail::utf8_multibyte_length(s.substr(pos));
          if (length == 0) {
            out += "\\ufffd";
            break;
          }
          codePoint &= 0x7fU >> length;
          for (std::size_t i = 1; i < length; ++i) {
            codePoint = (codePoint << 6) | (static_cast<unsigned char>(s[pos + i]) & 0x3fU);
          }
        }
        // YAML readers can reject these characters or interpret them as line breaks.
        if (codePoint < 0x20 || (codePoint >= 0x7f && codePoint <= 0x9f) ||
            codePoint == 0x2028 || codePoint == 0x2029 || codePoint == 0xfffe || codePoint == 0xffff) {
          out += "\\u";
          out += hex[codePoint >> 12];
          out += hex[(codePoint >> 8) & 0x0f];
          out += hex[(codePoint >> 4) & 0x0f];
          out += hex[codePoint & 0x0f];
        } else {
          out.append(s.data() + pos, length);
        }
        pos += length - 1;
        break;
      }
    }
    start = pos + 1;
  }
  out.append(s.substr(start));
  return out;
}

} // namespace json_utils

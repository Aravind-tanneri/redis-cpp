#include "resp.hpp"

#include <algorithm>
#include <cctype>
#include <charconv>

namespace {

bool parse_non_negative_int(std::string_view input, size_t start, size_t end, int& out) {
  if (start >= end) return false;
  auto [ptr, ec] = std::from_chars(input.data() + start, input.data() + end, out);
  return ec == std::errc{} && ptr == input.data() + end && out >= 0;
}

}  // namespace

std::string to_upper(std::string s) {
  std::transform(s.begin(), s.end(), s.begin(),
                 [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
  return s;
}

std::string encode_simple_string(const std::string& value) {
  return "+" + value + "\r\n";
}

std::string encode_error(const std::string& message) {
  return "-" + message + "\r\n";
}

std::string encode_integer(long long value) {
  return ":" + std::to_string(value) + "\r\n";
}

std::string encode_bulk_string(const std::string& value) {
  return "$" + std::to_string(value.size()) + "\r\n" + value + "\r\n";
}

std::string encode_null_bulk_string() {
  return "$-1\r\n";
}

std::string encode_array(const std::vector<std::string>& items) {
  std::string out = "*" + std::to_string(items.size()) + "\r\n";
  for (const auto& item : items) {
    out += encode_bulk_string(item);
  }
  return out;
}

ParseStatus parse_resp_array(std::string_view input,
                             std::vector<std::string>& args,
                             size_t& consumed) {
  args.clear();
  consumed = 0;
  if (input.empty()) return ParseStatus::Incomplete;
  if (input[0] != '*') return ParseStatus::Error;

  size_t pos = 1;
  size_t line_end = input.find("\r\n", pos);
  if (line_end == std::string_view::npos) return ParseStatus::Incomplete;

  int count = 0;
  if (!parse_non_negative_int(input, pos, line_end, count) ||
      static_cast<size_t>(count) > kMaxRespArrayLen) {
    return ParseStatus::Error;
  }
  pos = line_end + 2;

  args.reserve(static_cast<size_t>(count));
  for (int i = 0; i < count; ++i) {
    if (pos >= input.size()) return ParseStatus::Incomplete;
    if (input[pos] != '$') return ParseStatus::Error;
    pos += 1;

    line_end = input.find("\r\n", pos);
    if (line_end == std::string_view::npos) return ParseStatus::Incomplete;

    int len = 0;
    if (!parse_non_negative_int(input, pos, line_end, len) ||
        static_cast<size_t>(len) > kMaxRespBulkLen) {
      return ParseStatus::Error;
    }
    pos = line_end + 2;

    if (pos + static_cast<size_t>(len) + 2 > input.size()) {
      return ParseStatus::Incomplete;
    }
    if (input[pos + static_cast<size_t>(len)] != '\r' ||
        input[pos + static_cast<size_t>(len) + 1] != '\n') {
      return ParseStatus::Error;
    }

    args.emplace_back(input.substr(pos, static_cast<size_t>(len)));
    pos += static_cast<size_t>(len) + 2;
  }

  consumed = pos;
  return ParseStatus::Ok;
}

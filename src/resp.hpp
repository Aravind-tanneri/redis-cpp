#pragma once

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

enum class ParseStatus { Ok, Incomplete, Error };

// Safety caps to prevent OOM/DoS from oversized RESP2 frames.
constexpr size_t kMaxRespArrayLen = 1024 * 1024;           // 1,048,576 elements
constexpr size_t kMaxRespBulkLen = 512ULL * 1024 * 1024;   // 512 MiB (matches Redis)

std::string to_upper(std::string s);

std::string encode_simple_string(const std::string& value);
std::string encode_error(const std::string& message);
std::string encode_integer(long long value);
std::string encode_bulk_string(const std::string& value);
std::string encode_null_bulk_string();
std::string encode_array(const std::vector<std::string>& items);

// Parses one complete RESP2 Array of Bulk Strings and sets bytes consumed.
ParseStatus parse_resp_array(std::string_view input,
                             std::vector<std::string>& args,
                             size_t& consumed);

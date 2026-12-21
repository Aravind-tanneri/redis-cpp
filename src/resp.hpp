#pragma once

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

enum class ParseStatus { Ok, Incomplete, Error };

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

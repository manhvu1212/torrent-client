#pragma once

#include "common.hpp"

#include <initializer_list>

// Small helpers to read JSON requests. They throw api_error 400 with a message for the user.

std::string decode_base64(std::string_view in);
std::string encode_base64(std::string const& in);

std::string text(json::object const& o, char const* key);
bool boolean(json::object const& o, char const* key);
int integer(json::value const& v, char const* key, std::int64_t low, std::int64_t high);
void only_keys(json::object const& o, std::initializer_list<std::string_view> allowed);
std::string absolute_path(json::object const& o, char const* key);

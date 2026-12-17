#pragma once

#include <boost/json.hpp>
#include <stdexcept>
#include <string>
#include <string_view>

namespace json = boost::json;

inline constexpr char const* app_version = "0.3.4";

// An error the API reports to the client as {"error": {"code", "message"}}.
struct api_error : std::runtime_error
{
	api_error(int status_, std::string code_, std::string const& message)
		: std::runtime_error(message), status(status_), code(std::move(code_)) {}
	int status;
	std::string code;
};

// Names and messages come from strangers: torrents, peers, trackers, feeds. Every byte that is not part of valid UTF-8
// becomes U+FFFD.
std::string valid_utf8(std::string_view text);

// For everything that leaves this process. A browser closes a WebSocket that sends invalid UTF-8.
std::string to_text(json::value const& v);

// Writes one JSON object per line to stderr. Thread-safe.
void log(std::string_view level, std::string_view message, json::object fields = {});

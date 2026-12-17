#pragma once

#include <boost/json.hpp>
#include <stdexcept>
#include <string>
#include <string_view>

namespace json = boost::json;

inline constexpr char const* app_version = "0.3.0";

// An error the API reports to the client as {"error": {"code", "message"}}.
struct api_error : std::runtime_error
{
	api_error(int status_, std::string code_, std::string const& message)
		: std::runtime_error(message), status(status_), code(std::move(code_)) {}
	int status;
	std::string code;
};

// Writes one JSON object per line to stderr. Thread-safe.
void log(std::string_view level, std::string_view message, json::object fields = {});

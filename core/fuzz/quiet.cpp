#include "common.hpp"

#include <cstdlib>
#include <iostream>

// In place of log.cpp. TC_FUZZ_LOG=1 shows the log when a finding is replayed.
void log(std::string_view level, std::string_view message, json::object fields)
{
	static bool const on = std::getenv("TC_FUZZ_LOG") != nullptr;
	std::string const text = json::serialize(fields); // always, so that this is covered too
	if (on) std::cerr << level << " " << message << " " << text << std::endl;
}

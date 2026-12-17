#pragma once

#include <cstdint>

// What this process uses now, to find leaks over days in the log. -1 where the system does not say.
struct process_usage
{
	std::int64_t memory = -1; // bytes that only this process uses (private bytes on Windows, resident on Linux)
	std::int64_t handles = -1; // open handles on Windows, file descriptors on Linux
	std::int64_t threads = -1;
	double cpu_seconds = -1; // since the start
};

process_usage measure_process();

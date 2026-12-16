#include "common.hpp"

#include <chrono>
#include <cstdio>
#include <ctime>
#include <mutex>

void log(std::string_view level, std::string_view message, json::object fields)
{
	auto const now = std::chrono::system_clock::now();
	std::time_t const t = std::chrono::system_clock::to_time_t(now);
	std::tm tm{};
#ifdef _WIN32
	gmtime_s(&tm, &t);
#else
	gmtime_r(&t, &tm);
#endif
	char stamp[40];
	std::size_t const n = std::strftime(stamp, sizeof(stamp), "%Y-%m-%dT%H:%M:%S", &tm);
	auto const ms = std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count() % 1000;
	std::snprintf(stamp + n, sizeof(stamp) - n, ".%03dZ", int(ms));

	json::object line{{"ts", stamp}, {"level", level}, {"msg", message}};
	for (auto& f : fields) line[f.key()] = std::move(f.value());
	std::string const text = json::serialize(line) + "\n";

	static std::mutex mutex;
	std::lock_guard const lock(mutex);
	std::fwrite(text.data(), 1, text.size(), stderr);
	std::fflush(stderr);
}

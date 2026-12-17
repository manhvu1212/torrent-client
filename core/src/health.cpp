#include "health.hpp"

#ifdef _WIN32
#include <windows.h>
#include <psapi.h>
#include <tlhelp32.h>
#else
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <unistd.h>
#endif

process_usage measure_process()
{
	process_usage u;
#ifdef _WIN32
	HANDLE const self = GetCurrentProcess();
	PROCESS_MEMORY_COUNTERS_EX memory{};
	if (GetProcessMemoryInfo(self, reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&memory), sizeof(memory))) u.memory = std::int64_t(memory.PrivateUsage);
	DWORD handles = 0;
	if (GetProcessHandleCount(self, &handles)) u.handles = handles;
	FILETIME created, ended, kernel, user;
	if (GetProcessTimes(self, &created, &ended, &kernel, &user))
	{
		auto const seconds = [](FILETIME const& t) { return double((std::uint64_t(t.dwHighDateTime) << 32) | t.dwLowDateTime) / 1e7; };
		u.cpu_seconds = seconds(kernel) + seconds(user);
	}
	if (HANDLE const all = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0); all != INVALID_HANDLE_VALUE)
	{
		THREADENTRY32 t{};
		t.dwSize = sizeof(t);
		u.threads = 0;
		for (BOOL more = Thread32First(all, &t); more; more = Thread32Next(all, &t))
			if (t.th32OwnerProcessID == GetCurrentProcessId()) ++u.threads;
		CloseHandle(all);
	}
#else
	std::ifstream statm("/proc/self/statm");
	std::int64_t total = 0, resident = 0;
	if (statm >> total >> resident) u.memory = resident * sysconf(_SC_PAGESIZE);
	std::error_code ec;
	u.handles = 0;
	for (auto i = std::filesystem::directory_iterator("/proc/self/fd", ec); !ec && i != std::filesystem::directory_iterator(); i.increment(ec)) ++u.handles;
	if (ec) u.handles = -1;
	std::ifstream stat("/proc/self/stat");
	std::string line;
	if (std::getline(stat, line))
	{
		// The name in brackets may contain spaces; the fields after it are numbered from 3.
		std::istringstream rest(line.substr(line.rfind(')') + 2));
		std::string field;
		double user = 0, system = 0;
		for (int n = 3; rest >> field; ++n)
		{
			if (n == 14) user = std::stod(field);
			if (n == 15) system = std::stod(field);
			if (n == 20) u.threads = std::stoll(field);
		}
		u.cpu_seconds = (user + system) / double(sysconf(_SC_CLK_TCK));
	}
#endif
	return u;
}

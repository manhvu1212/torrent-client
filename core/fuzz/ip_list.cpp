// Block lists: files from the internet.

#include "ip_list.hpp"
#include "common.hpp"

#include <cstdint>
#include <sstream>

extern "C" int LLVMFuzzerTestOneInput(std::uint8_t const* data, std::size_t size)
{
	std::istringstream in(std::string(reinterpret_cast<char const*>(data), size));
	try { parse_ip_list(in).filter.export_filter(); }
	catch (api_error const&) {}
	return 0;
}

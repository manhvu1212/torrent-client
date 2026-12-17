// RSS and Atom feeds, the filter words of rules and the recognition of episodes: text from any web server.
// Input: the filter, a line break, the feed.

#include "rss.hpp"

#include <cstdint>
#include <cstdlib>
#include <string>

extern "C" int LLVMFuzzerTestOneInput(std::uint8_t const* data, std::size_t size)
{
	std::string_view const input(reinterpret_cast<char const*>(data), size);
	auto const line = input.find('\n');
	std::string_view const filter = input.substr(0, line);
	std::string const xml(line == input.npos ? std::string_view{} : input.substr(line + 1));
	filter_matches(filter, xml.substr(0, 300));
	episode_of(std::string_view(xml).substr(0, 300));
	try
	{
		for (auto const& item : parse_feed(xml).items)
		{
			if (item.url.empty() || item.title.empty() || item.guid.empty()) std::abort();
			filter_matches(filter, item.title);
			episode_of(item.title);
		}
	}
	catch (api_error const&) {}
	return 0;
}

#include "ip_list.hpp"
#include "common.hpp"

#include <boost/asio/ip/address.hpp>
#include <boost/asio/ip/network_v4.hpp>
#include <boost/asio/ip/network_v6.hpp>

#include <fstream>
#include <optional>
#include <string_view>

namespace ip = boost::asio::ip;

namespace {

std::string_view trim(std::string_view s)
{
	auto const from = s.find_first_not_of(" \t\r");
	return from == s.npos ? std::string_view{} : s.substr(from, s.find_last_not_of(" \t\r") - from + 1);
}

// eMule lists write 001.002.003.004; address parsers would refuse or misread the zeros.
std::optional<ip::address> address(std::string_view s)
{
	s = trim(s);
	std::string clean;
	bool const v6 = s.find(':') != s.npos;
	for (std::size_t i = 0; i < s.size(); ++i)
	{
		bool const first = i == 0 || s[i - 1] == '.';
		if (!v6 && first)
			while (i + 1 < s.size() && s[i] == '0' && s[i + 1] >= '0' && s[i + 1] <= '9') ++i;
		clean += s[i];
	}
	boost::system::error_code ec;
	auto const a = ip::make_address(clean, ec);
	return ec ? std::nullopt : std::optional(a);
}

struct range { ip::address first, last; };

std::optional<range> parse(std::string_view line)
{
	if (auto const comma = line.find(','); comma != line.npos)
	{
		// range , level , description
		std::string_view const level = trim(line.substr(comma + 1, line.find(',', comma + 1) - comma - 1));
		if (level.size() == 3 && level.find_first_not_of("0123456789") == level.npos && level > "127") return std::nullopt;
		line = line.substr(0, comma);
	}
	line = trim(line);
	if (auto const slash = line.find('/'); slash != line.npos)
	{
		boost::system::error_code ec;
		if (auto const n = ip::make_network_v4(std::string(line), ec); !ec) return range{n.network(), n.broadcast()};
		auto const n = ip::make_network_v6(std::string(line), ec);
		if (ec) return std::nullopt;
		auto last = n.network().to_bytes();
		for (int bit = n.prefix_length(); bit < 128; ++bit) last[std::size_t(bit) / 8] |= static_cast<unsigned char>(0x80 >> (bit % 8));
		return range{n.network(), ip::address_v6(last)};
	}
	if (auto const dash = line.rfind('-'); dash != line.npos)
	{
		auto const last = address(line.substr(dash + 1));
		std::string_view head = line.substr(0, dash);
		auto first = address(head);
		if (!first && head.rfind(':') != head.npos) first = address(head.substr(head.rfind(':') + 1)); // text:first-last
		if (!first || !last || first->is_v4() != last->is_v4() || *last < *first) return std::nullopt;
		return range{*first, *last};
	}
	if (auto const a = address(line)) return range{*a, *a};
	return std::nullopt;
}

} // namespace

ip_list read_ip_list(std::string const& file)
{
	std::ifstream in(file);
	if (!in) throw api_error(400, "invalid_setting", "ip_filter_file: cannot read this file");
	return parse_ip_list(in);
}

ip_list parse_ip_list(std::istream& in)
{
	ip_list list;
	std::string line;
	while (std::getline(in, line))
	{
		std::string_view const s = trim(line);
		if (s.empty() || s[0] == '#' || s.substr(0, 2) == "//") continue;
		if (auto const r = parse(s))
		{
			list.filter.add_rule(r->first, r->last, lt::ip_filter::blocked);
			++list.rules;
		}
		else ++list.ignored;
	}
	if (list.rules == 0) throw api_error(400, "invalid_setting", "ip_filter_file: there are no addresses in this file");
	return list;
}

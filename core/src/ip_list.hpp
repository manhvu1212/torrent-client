#pragma once

#include <libtorrent/ip_filter.hpp>

#include <istream>
#include <string>

// Reads a block list. Every line is one of: "1.2.3.4", "1.2.3.0/24", "1.2.3.0 - 1.2.3.9", the eMule format
// ("001.002.003.000 - 001.002.003.009 , 100 , text", levels from 128 are allowed) or PeerGuardian ("text:1.2.3.0-1.2.3.9").
// IPv6 works in the first three. Lines that cannot be read are counted, not fatal.
struct ip_list
{
	lt::ip_filter filter;
	int rules = 0, ignored = 0;
};

// Throws api_error when the file cannot be read or holds no rule at all.
ip_list read_ip_list(std::string const& file);
ip_list parse_ip_list(std::istream& in);

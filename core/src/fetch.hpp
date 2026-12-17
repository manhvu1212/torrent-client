#pragma once

#include <atomic>
#include <string>

// How to reach the outside: the same way as peer traffic, so that a proxy or a VPN address also covers these requests.
struct fetch_options
{
	std::string proxy, proxy_username, proxy_password; // proxy is a curl URL such as socks5h://host:1080; empty = none
	std::string local_address; // empty = any
	std::string device; // of the operating system; empty = any
	std::atomic<bool> const* cancelled = nullptr; // becomes true when nobody waits any more
	unsigned index_v4 = 0, index_v6 = 0; // the same adapter for Windows
};

struct fetched
{
	std::string body;
	std::string magnet; // set instead of body when the address leads to a magnet link
};

// Reads an http(s) address. Blocks. Throws api_error (400 for a bad address, 502 when it cannot be read).
fetched fetch(std::string const& url, fetch_options const& options);

// Sends a JSON text with POST. Throws api_error unless the server answers with a 2xx status.
void post_json(std::string const& url, std::string const& body, fetch_options const& options);

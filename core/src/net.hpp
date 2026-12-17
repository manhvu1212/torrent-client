#pragma once

#include <string>
#include <vector>

// A network adapter of this computer.
struct net_interface
{
	std::string name; // what the user sees: "Ethernet 2", "wg0"
	std::string device; // what libtorrent calls it: the GUID on Windows, otherwise the name
	unsigned index_v4 = 0, index_v6 = 0;
	std::vector<std::string> addresses; // usable ones: up, and not link-local
};

// All adapters except the loopback, also those that are down.
std::vector<net_interface> net_interfaces();

// The adapter with this name; without addresses when it is down or does not exist.
net_interface find_interface(std::string const& name);

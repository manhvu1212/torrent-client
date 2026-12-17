#include "net.hpp"

#include <boost/asio/ip/address.hpp>

#include <algorithm>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
#else
#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>
#endif

namespace {

void add_address(net_interface& n, sockaddr const* a)
{
	namespace ip = boost::asio::ip;
	ip::address address;
	if (a && a->sa_family == AF_INET)
		address = ip::address_v4(ntohl(reinterpret_cast<sockaddr_in const*>(a)->sin_addr.s_addr));
	else if (a && a->sa_family == AF_INET6)
	{
		ip::address_v6::bytes_type bytes;
		auto const* const raw = reinterpret_cast<unsigned char const*>(&reinterpret_cast<sockaddr_in6 const*>(a)->sin6_addr);
		std::copy(raw, raw + bytes.size(), bytes.begin());
		ip::address_v6 const v6(bytes);
		if (v6.is_link_local()) return;
		address = v6;
	}
	else return;
	// Windows gives an adapter that got no answer from DHCP an address from 169.254/16.
	if (address.is_unspecified() || (address.is_v4() && (address.to_v4().to_uint() >> 16) == 0xa9fe)) return;
	n.addresses.push_back(address.to_string());
}

#ifdef _WIN32
std::string narrow(wchar_t const* s)
{
	std::string out(std::size_t(WideCharToMultiByte(CP_UTF8, 0, s, -1, nullptr, 0, nullptr, nullptr)), '\0');
	WideCharToMultiByte(CP_UTF8, 0, s, -1, out.data(), int(out.size()), nullptr, nullptr);
	if (!out.empty()) out.pop_back(); // the terminator
	return out;
}
#endif

} // namespace

std::vector<net_interface> net_interfaces()
{
	std::vector<net_interface> all;
#ifdef _WIN32
	ULONG size = 32 * 1024;
	std::vector<char> buffer;
	ULONG result = ERROR_BUFFER_OVERFLOW;
	for (int i = 0; i < 5 && result == ERROR_BUFFER_OVERFLOW; ++i)
	{
		buffer.resize(size);
		result = GetAdaptersAddresses(AF_UNSPEC, GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER, nullptr,
			reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buffer.data()), &size);
	}
	if (result != NO_ERROR) return all;
	for (auto const* a = reinterpret_cast<IP_ADAPTER_ADDRESSES const*>(buffer.data()); a; a = a->Next)
	{
		if (a->IfType == IF_TYPE_SOFTWARE_LOOPBACK) continue;
		net_interface n{narrow(a->FriendlyName), a->AdapterName, a->IfIndex, a->Ipv6IfIndex, {}};
		if (a->OperStatus == IfOperStatusUp)
			for (auto const* u = a->FirstUnicastAddress; u; u = u->Next) add_address(n, u->Address.lpSockaddr);
		all.push_back(std::move(n));
	}
#else
	ifaddrs* list = nullptr;
	if (getifaddrs(&list) != 0) return all;
	for (auto const* a = list; a; a = a->ifa_next)
	{
		if (a->ifa_flags & IFF_LOOPBACK) continue;
		auto i = std::find_if(all.begin(), all.end(), [&](net_interface const& n) { return n.name == a->ifa_name; });
		if (i == all.end())
		{
			unsigned const index = if_nametoindex(a->ifa_name);
			i = all.insert(all.end(), {a->ifa_name, a->ifa_name, index, index, {}});
		}
		// A VPN tunnel has no carrier to report, so IFF_RUNNING is not asked for.
		if (a->ifa_flags & IFF_UP) add_address(*i, a->ifa_addr);
	}
	freeifaddrs(list);
#endif
	return all;
}

net_interface find_interface(std::string const& name)
{
	for (auto& n : net_interfaces())
		if (n.name == name) return n;
	return {name, {}, 0, 0, {}};
}

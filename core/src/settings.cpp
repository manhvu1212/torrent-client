#include "settings.hpp"

#include <libtorrent/alert.hpp>

#include <boost/asio/ip/address.hpp>
#include <filesystem>
#include <limits>
#include <map>
#include <set>

namespace {

constexpr std::int64_t int_max = std::numeric_limits<int>::max();

struct int_range { std::int64_t low, high; };
std::map<std::string, int_range> const int_keys{
	{"listen_port", {1, 65535}},
	{"download_rate_limit", {0, int_max}}, // bytes/s, 0 = unlimited
	{"upload_rate_limit", {0, int_max}},
	{"active_downloads", {-1, int_max}}, // -1 = unlimited
	{"active_seeds", {-1, int_max}},
	{"active_limit", {-1, int_max}},
	{"max_connections", {2, int_max}},
	{"proxy_port", {0, 65535}},
	{"alt_download_rate_limit", {0, int_max}}, // used in limited hours and while alt_speed is on
	{"alt_upload_rate_limit", {0, int_max}},
	{"seed_ratio_limit", {0, 1000000}}, // percent, 0 = no limit
	{"seed_time_limit", {0, int_max}}, // minutes, 0 = no limit
	{"rss_interval", {0, 10080}}, // minutes, 0 = only by hand
	{"remote_port", {1, 65535}},
	{"qbt_port", {1, 65535}},
};
std::set<std::string> const bool_keys{"dht", "lsd", "pex", "utp", "port_forwarding", "proxy_peers", "alt_speed", "schedule_enabled", "remote_enabled",
	"limit_local_peers", "webtorrent", "qbt_enabled"};
std::map<std::string, std::set<std::string>> const enum_keys{
	{"encryption", {"preferred", "required", "disabled"}},
	{"proxy_type", {"none", "socks5", "http"}},
};
std::set<std::string> const text_keys{"download_dir", "listen_address", "proxy_host", "proxy_username", "proxy_password", "schedule",
	"ip_filter_file", "network_interface", "webhook_url", "stun_server"};

[[noreturn]] void invalid(std::string const& key, std::string const& why)
{ throw api_error(400, "invalid_setting", key + ": " + why); }

// The list with all fields filled in: {path, save_path, label, subfolders, keep_folders, paused}
json::array watch_folders(json::value const& v)
{
	char const* const key = "watch_folders";
	if (!v.is_array() || v.get_array().size() > 100) invalid(key, "must be an array of at most 100 folders");
	json::array list;
	std::set<std::string> seen;
	for (auto const& item : v.get_array())
	{
		if (!item.is_object()) invalid(key, "every entry must be an object");
		json::object folder{{"path", ""}, {"save_path", ""}, {"label", ""}, {"subfolders", true}, {"keep_folders", false}, {"paused", false}};
		for (auto const& kv : item.get_object())
		{
			auto* const field = folder.if_contains(kv.key());
			if (!field) invalid(key, "unknown field " + std::string(kv.key()));
			if (field->is_bool() ? !kv.value().is_bool() : !kv.value().is_string()) invalid(key, std::string(kv.key()) + " has the wrong type");
			*field = kv.value();
		}
		std::string const path(folder.at("path").as_string()), target(folder.at("save_path").as_string());
		if (!std::filesystem::path(path).is_absolute()) invalid(key, "path must be absolute");
		if (!target.empty() && !std::filesystem::path(target).is_absolute()) invalid(key, "save_path must be empty or absolute");
		if (!seen.insert(path).second) invalid(key, "a folder can only be in the list once");
		list.push_back(std::move(folder));
	}
	return list;
}

void check(std::string const& key, json::value const& v)
{
	if (auto const i = int_keys.find(key); i != int_keys.end())
	{
		if (!v.is_int64() || v.get_int64() < i->second.low || v.get_int64() > i->second.high)
			invalid(key, "must be an integer from " + std::to_string(i->second.low) + " to " + std::to_string(i->second.high));
	}
	else if (bool_keys.count(key))
	{
		if (!v.is_bool()) invalid(key, "must be true or false");
	}
	else if (auto const e = enum_keys.find(key); e != enum_keys.end())
	{
		if (!v.is_string() || !e->second.count(std::string(v.get_string()))) invalid(key, "unknown value");
	}
	else if (text_keys.count(key))
	{
		if (!v.is_string()) invalid(key, "must be a string");
		if (key == "download_dir" && !std::filesystem::path(std::string(v.get_string())).is_absolute())
			invalid(key, "must be an absolute path");
		if (key == "ip_filter_file" && !v.get_string().empty()
			&& !std::filesystem::path(std::string(v.get_string())).is_absolute())
			invalid(key, "must be empty or an absolute path");
		if (key == "schedule" && (v.get_string().size() != 7 * 24
			|| std::string_view(v.get_string()).find_first_not_of("012") != std::string_view::npos))
			invalid(key, "must be 168 digits, one per hour from Monday 0:00: 0 = normal, 1 = limited, 2 = stopped");
		boost::system::error_code ec;
		if (key == "listen_address" && !v.get_string().empty()) boost::asio::ip::make_address(std::string(v.get_string()), ec);
		if (ec) invalid(key, "must be empty or an IP address");
		if (key == "network_interface" && std::string_view(v.get_string()).find_first_of(",:") != std::string_view::npos)
			invalid(key, "must be empty or the name of a network adapter");
		if (key == "stun_server" && !v.get_string().empty() && std::string_view(v.get_string()).find(':') == std::string_view::npos)
			invalid(key, "must be empty or look like host:port");
		if (key == "webhook_url" && !v.get_string().empty() && !v.get_string().starts_with("http://") && !v.get_string().starts_with("https://"))
			invalid(key, "must be empty or an http(s) address");
	}
	else if (key == "watch_folders") watch_folders(v);
	else invalid(key, "unknown setting");
}

} // namespace

settings::settings(json::object const& saved, std::string const& default_download_dir)
	: m_values{
		{"download_dir", default_download_dir},
		{"listen_address", ""},
		{"network_interface", ""},
		{"listen_port", 6881},
		{"download_rate_limit", 0},
		{"upload_rate_limit", 0},
		{"active_downloads", 5},
		{"active_seeds", 10},
		{"active_limit", 500},
		{"max_connections", 500},
		{"dht", true},
		{"lsd", true},
		{"pex", true},
		{"utp", true},
		{"webtorrent", true},
		{"stun_server", "stun.l.google.com:19302"},
		{"port_forwarding", true},
		{"encryption", "preferred"},
		{"proxy_type", "none"},
		{"proxy_host", ""},
		{"proxy_port", 0},
		{"proxy_username", ""},
		{"proxy_password", ""},
		{"proxy_peers", true},
		{"limit_local_peers", false},
		{"alt_speed", false},
		{"alt_download_rate_limit", 1024 * 1024},
		{"alt_upload_rate_limit", 256 * 1024},
		{"schedule_enabled", false},
		{"schedule", std::string(7 * 24, '0')},
		{"seed_ratio_limit", 0},
		{"seed_time_limit", 0},
		{"watch_folders", json::array{}},
		{"ip_filter_file", ""},
		{"rss_interval", 30},
		{"remote_enabled", false},
		{"remote_port", 7117},
		{"qbt_enabled", false},
		{"qbt_port", 8080},
		{"webhook_url", ""}}
{
	// A value that another version wrote must not stop the start.
	for (auto const& kv : saved)
	{
		json::object one;
		if (kv.key() == "watch_dir") // until version 0.3: one folder, without those below it
		{
			if (!kv.value().is_string() || kv.value().get_string().empty()) continue;
			one["watch_folders"] = json::array{json::object{{"path", kv.value()}, {"subfolders", false}}};
		}
		else one[kv.key()] = kv.value();
		try { patch(one); }
		catch (api_error const& e) { log("warn", "ignoring a saved setting", {{"error", e.what()}}); }
	}
}

void settings::patch(json::object const& patch)
{
	for (auto const& kv : patch) check(std::string(kv.key()), kv.value());
	json::object next = m_values;
	for (auto const& kv : patch) next[kv.key()] = kv.key() == "watch_folders" ? json::value(watch_folders(kv.value())) : kv.value();
	// With a proxy libtorrent listens on all adapters, so the promise of network_interface could not be kept.
	if (!next.at("network_interface").as_string().empty() && next.at("proxy_type").as_string() != "none")
		invalid("network_interface", "cannot be used together with a proxy");
	m_values = std::move(next);
}

json::object settings::public_values() const
{
	json::object v = m_values;
	v["proxy_password_set"] = !m_values.at("proxy_password").as_string().empty();
	v.erase("proxy_password");
	return v;
}

int settings::mode(std::tm const& local) const
{
	int const now = flag("schedule_enabled")
		? m_values.at("schedule").as_string()[std::size_t((local.tm_wday + 6) % 7 * 24 + local.tm_hour)] - '0' : 0;
	return now == 0 && flag("alt_speed") ? 1 : now;
}

lt::settings_pack settings::pack(bool const limited, std::string const& device) const
{
	using sp = lt::settings_pack;
	auto integer = [&](char const* k) { return int(m_values.at(k).as_int64()); };
	auto flag = [&](char const* k) { return m_values.at(k).as_bool(); };
	auto text = [&](char const* k) { return std::string(m_values.at(k).as_string()); };

	sp p;
	p.set_str(sp::user_agent, std::string("torrent-client/") + app_version);
	p.set_int(sp::alert_mask, lt::alert_category::status | lt::alert_category::error | lt::alert_category::storage);
	p.set_int(sp::alert_queue_size, 100000);

	// Measured in P0 (p0-results.md): libtorrent writes through on Windows, which costs a factor 2-4, and its UDP
	// buffer is smaller than the uTP receive window, which costs packets.
	p.set_int(sp::disk_io_write_mode, sp::enable_os_cache);
	p.set_int(sp::recv_socket_buffer_size, 4 * 1024 * 1024);
	p.set_int(sp::send_socket_buffer_size, 4 * 1024 * 1024);

	// The default of 60 s is felt after every pause when a torrent has few peers.
	p.set_int(sp::min_reconnect_time, 10);

	std::string const port = std::to_string(integer("listen_port"));
	std::string const address = text("listen_address");
	bool const bound = !text("network_interface").empty();
	if (bound)
	{
		// libtorrent binds every socket to the device. A name that does not exist lets nothing through.
		p.set_str(sp::listen_interfaces, device.empty() ? "" : device + ":" + port);
		p.set_str(sp::outgoing_interfaces, device.empty() ? "no-adapter" : device);
	}
	else if (address.empty()) p.set_str(sp::listen_interfaces, "0.0.0.0:" + port + ",[::]:" + port);
	else p.set_str(sp::listen_interfaces, (address.find(':') == address.npos ? address : "[" + address + "]") + ":" + port);
	if (!bound) p.set_str(sp::outgoing_interfaces, address);
	p.set_int(sp::download_rate_limit, integer(limited ? "alt_download_rate_limit" : "download_rate_limit"));
	p.set_int(sp::upload_rate_limit, integer(limited ? "alt_upload_rate_limit" : "upload_rate_limit"));
	p.set_int(sp::active_downloads, integer("active_downloads"));
	p.set_int(sp::active_seeds, integer("active_seeds"));
	p.set_int(sp::active_limit, integer("active_limit"));
	p.set_int(sp::connections_limit, integer("max_connections"));
	p.set_bool(sp::enable_dht, flag("dht"));
	p.set_bool(sp::enable_lsd, flag("lsd"));
	p.set_bool(sp::enable_incoming_utp, flag("utp"));
	p.set_bool(sp::enable_outgoing_utp, flag("utp"));
	// WebRTC picks its adapters itself and tells peers the addresses of all of them. Without offers libtorrent does not even
	// contact such trackers.
	p.set_int(sp::max_webtorrent_offers, flag("webtorrent") && !bound && address.empty() ? 10 : 0);
	p.set_str(sp::webtorrent_stun_server, text("stun_server"));
	p.set_bool(sp::enable_upnp, flag("port_forwarding") && !bound); // the router cannot forward into a VPN, and it joins a group on any adapter
	p.set_bool(sp::enable_natpmp, flag("port_forwarding"));

	std::string const enc = text("encryption");
	int const policy = enc == "required" ? sp::pe_forced : enc == "disabled" ? sp::pe_disabled : sp::pe_enabled;
	p.set_int(sp::in_enc_policy, policy);
	p.set_int(sp::out_enc_policy, policy);

	std::string const proxy = text("proxy_type");
	bool const login = !text("proxy_username").empty();
	p.set_int(sp::proxy_type, proxy == "socks5" ? (login ? sp::socks5_pw : sp::socks5)
		: proxy == "http" ? (login ? sp::http_pw : sp::http) : sp::none);
	p.set_str(sp::proxy_hostname, text("proxy_host"));
	p.set_int(sp::proxy_port, integer("proxy_port"));
	p.set_str(sp::proxy_username, text("proxy_username"));
	p.set_str(sp::proxy_password, text("proxy_password"));
	p.set_bool(sp::proxy_peer_connections, flag("proxy_peers"));
	return p;
}

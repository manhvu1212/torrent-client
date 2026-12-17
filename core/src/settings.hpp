#pragma once

#include "common.hpp"

#include <ctime>
#include <libtorrent/settings_pack.hpp>

// User settings. Kept as one validated JSON object: the same shape in the API and in the database.
class settings
{
public:
	settings(json::object const& saved, std::string const& default_download_dir);

	// Applies the known keys of `patch`; throws api_error and changes nothing when one is unknown or invalid.
	void patch(json::object const& patch);

	json::object const& values() const { return m_values; }
	// What clients see: the proxy password is replaced by "proxy_password_set".
	json::object public_values() const;
	// With the limits for `limited` hours instead of the normal ones. `device` is libtorrent's name for the adapter in the
	// setting network_interface; while that adapter is missing it is empty, and nothing can connect.
	lt::settings_pack pack(bool limited, std::string const& device) const;
	// What the schedule says for a local time: 0 = normal, 1 = limited, 2 = stopped. Without a schedule 0 or 1.
	int mode(std::tm const& local) const;

	std::string download_dir() const { return std::string(m_values.at("download_dir").as_string()); }
	std::int64_t integer(char const* key) const { return m_values.at(key).as_int64(); }
	bool flag(char const* key) const { return m_values.at(key).as_bool(); }
	std::string text(char const* key) const { return std::string(m_values.at(key).as_string()); }
	bool pex() const { return m_values.at("pex").as_bool(); }

private:
	json::object m_values;
};

#pragma once

#include "common.hpp"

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
	lt::settings_pack pack() const;

	std::string download_dir() const { return std::string(m_values.at("download_dir").as_string()); }
	bool pex() const { return m_values.at("pex").as_bool(); }

private:
	json::object m_values;
};

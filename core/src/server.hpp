#pragma once

#include "creator.hpp"
#include "engine.hpp"
#include "rss.hpp"

#include <boost/asio/io_context.hpp>
#include <boost/asio/ip/tcp.hpp>

#include <filesystem>
#include <functional>
#include <string>

struct server_options
{
	boost::asio::ip::tcp::endpoint listen;
	std::string token;
	std::filesystem::path web_root; // the user interface, served at /; empty = none
	std::function<void()> shutdown; // called after POST /api/v1/shutdown has been answered
};

// Binds the API and serves it on `io`. Returns the bound endpoint (the port may have been 0). Throws when it cannot bind.
// Opens a second port for other devices of the home network while the setting remote_enabled is on.
boost::asio::ip::tcp::endpoint start_server(boost::asio::io_context& io, engine& e, rss& feeds, creator& maker, server_options options);

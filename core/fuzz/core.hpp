#pragma once

// A whole core in this process, for the targets that need one. Includes server.cpp to reach its internal functions.

#include "../src/server.cpp"

#include <boost/asio/executor_work_guard.hpp>

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <thread>

#ifdef _WIN32
#include <process.h>
inline int process_id() { return _getpid(); }
#else
#include <unistd.h>
inline int process_id() { return getpid(); }
#endif

struct fuzz_core
{
	static constexpr char const* token = "0123456789abcdef0123456789abcdef";
	std::filesystem::path root = std::filesystem::temp_directory_path() / ("fuzz-" + std::to_string(process_id()));
	std::unique_ptr<store> db;
	std::unique_ptr<engine> core;
	std::unique_ptr<rss> feeds;
	std::unique_ptr<creator> maker;
	std::unique_ptr<qbittorrent> programs;
	asio::io_context io;
	std::shared_ptr<context> ctx;

	fuzz_core()
	{
		std::filesystem::create_directories(root / "src");
		std::filesystem::create_directories(root / "web");
		std::ofstream(root / "src" / "film.mkv") << std::string(40000, 'x');
		std::ofstream(root / "web" / "index.html") << "page";
		start(quiet());
	}

	void start(json::object const& settings)
	{
		db = std::make_unique<store>(root / "core.db");
		core = std::make_unique<engine>(*db, (root / "downloads").string(), settings);
		feeds = std::make_unique<rss>(*db, *core);
		maker = std::make_unique<creator>([this](std::string const& torrent, std::string const& directory) {
			core->add({{"torrent", torrent}, {"save_path", directory}}, true);
		});
		programs = std::make_unique<qbittorrent>(*core, *db, token);
		server_options options;
		options.token = token;
		options.web_root = root / "web";
		options.shutdown = [] {};
		ctx = std::make_shared<context>(io, *core, *feeds, *maker, *programs, options);
	}

	// What strangers have sent must not only be survived now, but also by the next start.
	void restart()
	{
		std::size_t const before = core->list().size();
		core->cancel_fetches();
		ctx.reset();
		programs.reset();
		maker.reset();
		feeds.reset();
		core.reset();
		db.reset();
		start({});
		if (core->list().size() != before) fail("torrents were lost", json::serialize(core->list()));
	}

	// Settings that keep it inside this computer and make the results repeatable.
	static json::object quiet()
	{
		return {{"listen_address", "127.0.0.1"}, {"listen_port", 6881}, {"network_interface", ""}, {"dht", false}, {"lsd", false}, {"port_forwarding", false},
			{"webtorrent", false}, {"proxy_type", "none"}, {"qbt_enabled", true}, {"qbt_port", 8080}, {"remote_enabled", false}, {"schedule_enabled", false},
			{"watch_folders", json::array{}}, {"ip_filter_file", ""}, {"webhook_url", ""}, {"rss_interval", 0}, {"alt_speed", false}, {"seed_ratio_limit", 0},
			{"seed_time_limit", 0}};
	}

	[[noreturn]] static void fail(std::string const& what, std::string_view text)
	{
		std::cerr << "\nFAILED: " << what << "\n" << text.substr(0, 2000) << std::endl;
		std::abort();
	}

	// What clients receive must be JSON in valid UTF-8; a browser closes a WebSocket that sends anything else.
	static void check_json(std::string const& text)
	{
		boost::system::error_code ec;
		json::parse(text, ec);
		if (ec) fail("not valid JSON: " + ec.message(), text);
	}
};

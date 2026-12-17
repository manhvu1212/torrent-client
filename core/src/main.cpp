// torrent-core: the engine as a service. It has no user interface; clients use the HTTP API.
//
//   torrent-core --data-dir DIR [--listen 127.0.0.1:7117] [--download-dir DIR] [--settings FILE]
//                [--web-root DIR]
//
// DIR/core.db holds all state. DIR/api.json tells local clients the URL and the token.
// FILE is a JSON object like the body of PATCH /api/v1/settings; it replaces saved settings at every start.
// --web-root is the built user interface (ui/dist), served at /.
// The environment variable TC_TOKEN replaces the generated token.

#include "engine.hpp"
#include "server.hpp"
#include "session_end.hpp"
#include "store.hpp"
#include "watcher.hpp"
#include "webhook.hpp"

#include <boost/asio/post.hpp>
#include <boost/asio/signal_set.hpp>
#include <boost/asio/steady_timer.hpp>

#include <csignal>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <random>
#include <thread>
#include <vector>

namespace fs = std::filesystem;
namespace asio = boost::asio;

namespace {

struct arguments
{
	fs::path data_dir, download_dir, settings, web_root;
	std::string listen = "127.0.0.1:7117";
};

arguments parse(int argc, char** argv)
{
	arguments a;
	for (int i = 1; i < argc; ++i)
	{
		std::string const key = argv[i];
		if (i + 1 >= argc) throw std::runtime_error("missing value for " + key);
		std::string const value = argv[++i];
		if (key == "--data-dir") a.data_dir = fs::absolute(value);
		else if (key == "--download-dir") a.download_dir = fs::absolute(value);
		else if (key == "--settings") a.settings = fs::absolute(value);
		else if (key == "--web-root") a.web_root = fs::absolute(value);
		else if (key == "--listen") a.listen = value;
		else throw std::runtime_error("unknown option " + key);
	}
	if (a.data_dir.empty()) throw std::runtime_error("--data-dir is required");
	if (a.download_dir.empty()) a.download_dir = a.data_dir / "downloads";
	return a;
}

asio::ip::tcp::endpoint parse_endpoint(std::string const& s)
{
	auto const colon = s.rfind(':');
	if (colon == s.npos) throw std::runtime_error("--listen must look like 127.0.0.1:7117");
	std::string host = s.substr(0, colon);
	if (host.size() > 1 && host.front() == '[' && host.back() == ']') host = host.substr(1, host.size() - 2);
	int const port = std::stoi(s.substr(colon + 1));
	if (port < 0 || port > 65535) throw std::runtime_error("the port of --listen is out of range");
	return {asio::ip::make_address(host), static_cast<unsigned short>(port)};
}

json::object load_overrides(fs::path const& file)
{
	if (file.empty()) return {};
	std::ifstream in(file);
	if (!in) throw std::runtime_error("cannot read " + file.string());
	json::value const v = json::parse(in);
	if (!v.is_object()) throw std::runtime_error(file.string() + " must hold a JSON object");
	return v.get_object();
}

std::string load_token(store& db)
{
	if (char const* env = std::getenv("TC_TOKEN"); env && *env)
	{
		if (std::string_view(env).size() < 16) throw std::runtime_error("TC_TOKEN must have at least 16 characters");
		return env;
	}
	if (auto const saved = db.get("token")) return {saved->begin(), saved->end()};
	std::random_device random;
	std::string token;
	for (int i = 0; i < 32; ++i) token += "0123456789abcdef"[random() & 15], token += "0123456789abcdef"[random() & 15];
	db.set("token", {token.begin(), token.end()});
	return token;
}

void write_api_file(fs::path const& file, std::string const& url, std::string const& token)
{
	// Written beside the final name first: a client never reads half a file.
	fs::path const temp = file.string() + ".tmp";
	{
		std::ofstream out(temp, std::ios::trunc);
		fs::permissions(temp, fs::perms::owner_read | fs::perms::owner_write);
		out << json::serialize(json::object{{"url", url}, {"token", token}}) << "\n";
		if (!out.flush()) throw std::runtime_error("cannot write " + temp.string());
	}
	fs::rename(temp, file);
}

} // namespace

int main(int argc, char** argv)
{
	arguments args;
	try { args = parse(argc, argv); }
	catch (std::exception const& e)
	{
		std::cerr << e.what() << "\nusage: torrent-core --data-dir DIR [--listen 127.0.0.1:7117] [--download-dir DIR] [--settings FILE] [--web-root DIR]\n";
		return 64;
	}

	try
	{
		fs::create_directories(args.data_dir);
		store db(args.data_dir / "core.db");
		std::string const token = load_token(db);
		engine core(db, args.download_dir.string(), load_overrides(args.settings));
		auto feeds = std::make_unique<rss>(db, core);
		auto maker = std::make_unique<creator>([&core](std::string const& torrent, std::string const& directory) {
			core.add({{"torrent", torrent}, {"save_path", directory}}, true);
		});

		qbittorrent programs(core, db, token);
		auto hook = std::make_unique<webhook>(core);
		auto folders = std::make_unique<watcher>(db, core);

		asio::io_context io;
		auto guard = asio::make_work_guard(io);
		asio::steady_timer delay(io);
		asio::signal_set signals(io, SIGINT, SIGTERM);
#ifdef SIGBREAK
		signals.add(SIGBREAK);
#endif
		signals.async_wait([&](auto ec, int) { if (!ec) io.stop(); });
		session_end windows_session([&] { io.stop(); });

		server_options options;
		options.listen = parse_endpoint(args.listen);
		options.token = token;
		options.web_root = args.web_root;
		options.shutdown = [&] {
			asio::post(io, [&] {
				delay.expires_after(std::chrono::milliseconds(200)); // the answer still has to go out
				delay.async_wait([&](auto ec) { if (!ec) io.stop(); });
			});
		};
		auto const bound = start_server(io, core, *feeds, *maker, programs, std::move(options));
		std::string const host = bound.address().is_v6() ? "[" + bound.address().to_string() + "]" : bound.address().to_string();
		std::string const url = "http://" + host + ":" + std::to_string(bound.port());
		if (!bound.address().is_loopback())
			log("warn", "the API is reachable from the network and is not encrypted", {{"url", url}});
		write_api_file(args.data_dir / "api.json", url, token);
		log("info", "ready", {{"url", url}, {"data_dir", args.data_dir.string()}});

		{
			std::vector<std::jthread> threads;
			for (int i = 0; i < 4; ++i) threads.emplace_back([&] { io.run(); core.cancel_fetches(); }); // another one may be in a fetch
		}
		log("info", "stopping");
		folders.reset();
		hook.reset();
		maker.reset();
		feeds.reset();
		core.stop();
		// Last: while this file exists, others wait for the state to be saved.
		std::error_code ignored;
		fs::remove(args.data_dir / "api.json", ignored);
		windows_session.finished();
		return 0;
	}
	catch (std::exception const& e)
	{
		log("error", "fatal", {{"error", e.what()}});
		return 1;
	}
}

// P0 spike CLI: create, seed and download torrents with libtorrent and report timings as JSON lines.
//
//   tc make <v1|v2|hybrid> <path> <out.torrent> <tracker-url> [piece-KiB]
//   tc seed <file.torrent> <save-dir> [options]
//   tc many <count> [options]      load that many fake seeding torrents, report cost
//   tc get  <file.torrent|magnet:...> <save-dir> [options]
//
// Options: --bind IP  --port N  --io default|pread|mmap|posix|disabled  --up KiB/s  --transport both|tcp|utp  --sequential  --linger
//          --watch-pct P (stop once that window is complete)  --window N  --deadline  --seek-after SEC
//          --set name=value (any libtorrent setting, repeatable)  --stats (transport used, uTP counters)  --trace (peer state every second)

#include <libtorrent/alert_types.hpp>
#include <libtorrent/create_torrent.hpp>
#include <libtorrent/torrent_status.hpp>
#include <libtorrent/disabled_disk_io.hpp>
#include <libtorrent/ip_filter.hpp>
#include <libtorrent/load_torrent.hpp>
#include <libtorrent/magnet_uri.hpp>
#include <libtorrent/mmap_disk_io.hpp>
#include <libtorrent/peer_info.hpp>
#include <libtorrent/posix_disk_io.hpp>
#include <libtorrent/pread_disk_io.hpp>
#include <libtorrent/session.hpp>
#include <libtorrent/session_params.hpp>
#include <libtorrent/session_stats.hpp>
#include <libtorrent/torrent_info.hpp>
#include <libtorrent/version.hpp>

#include <algorithm>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <random>
#include <set>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#ifdef __linux__
#include <time.h>
#include <unistd.h>
#endif

namespace fs = std::filesystem;
using clk = std::chrono::steady_clock;
using namespace std::chrono_literals;

namespace {

volatile std::sig_atomic_t g_stop = 0;
void on_signal(int) { g_stop = 1; }

struct options {
	std::string bind = "0.0.0.0";
	int port = 6881;
	std::string io = "default";
	int up_kib = 0;
	std::string transport = "both";
	bool sequential = false;
	bool linger = false;
	int watch_pct = -1;
	int window = 8;
	bool deadline = false;
	double seek_after = 0;
	std::vector<std::pair<std::string, std::string>> set;
	bool stats = false;
	bool trace = false;
};

options parse_options(std::vector<std::string> const& args, std::size_t first)
{
	options o;
	auto value = [&](std::size_t& i) -> std::string const& {
		if (i + 1 >= args.size()) throw std::runtime_error("missing value for " + args[i]);
		return args[++i];
	};
	for (std::size_t i = first; i < args.size(); ++i) {
		std::string const& a = args[i];
		if (a == "--bind") o.bind = value(i);
		else if (a == "--port") o.port = std::stoi(value(i));
		else if (a == "--io") o.io = value(i);
		else if (a == "--up") o.up_kib = std::stoi(value(i));
		else if (a == "--transport") o.transport = value(i);
		else if (a == "--sequential") o.sequential = true;
		else if (a == "--linger") o.linger = true;
		else if (a == "--watch-pct") o.watch_pct = std::stoi(value(i));
		else if (a == "--window") o.window = std::stoi(value(i));
		else if (a == "--stats") o.stats = true;
		else if (a == "--trace") o.trace = true;
		else if (a == "--set") {
			std::string const& kv = value(i);
			auto const eq = kv.find('=');
			if (eq == std::string::npos) throw std::runtime_error("--set wants name=value");
			o.set.emplace_back(kv.substr(0, eq), kv.substr(eq + 1));
		}
		else if (a == "--deadline") o.deadline = true;
		else if (a == "--seek-after") o.seek_after = std::stod(value(i));
		else throw std::runtime_error("unknown option " + a);
	}
	return o;
}

lt::session make_session(options const& o)
{
	lt::session_params p;
	auto& s = p.settings;
	s.set_str(lt::settings_pack::listen_interfaces, o.bind + ":" + std::to_string(o.port));
	s.set_int(lt::settings_pack::alert_mask, lt::alert_category::status | lt::alert_category::error
		| lt::alert_category::storage | lt::alert_category::piece_progress);
	s.set_int(lt::settings_pack::alert_queue_size, 200000);
	// The bench swarm is closed: peers come from the local tracker only.
	s.set_bool(lt::settings_pack::enable_dht, false);
	s.set_bool(lt::settings_pack::enable_lsd, false);
	s.set_bool(lt::settings_pack::enable_upnp, false);
	s.set_bool(lt::settings_pack::enable_natpmp, false);
	if (o.up_kib > 0) s.set_int(lt::settings_pack::upload_rate_limit, o.up_kib * 1024);

	if (o.transport == "tcp" || o.transport == "utp") {
		bool const tcp = o.transport == "tcp";
		s.set_bool(lt::settings_pack::enable_incoming_tcp, tcp);
		s.set_bool(lt::settings_pack::enable_outgoing_tcp, tcp);
		s.set_bool(lt::settings_pack::enable_incoming_utp, !tcp);
		s.set_bool(lt::settings_pack::enable_outgoing_utp, !tcp);
	}
	else if (o.transport != "both") throw std::runtime_error("unknown --transport " + o.transport);

	// libtorrent writes through to the disk on Windows, which costs a factor 2-4 here. Use the OS cache everywhere.
	s.set_int(lt::settings_pack::disk_io_write_mode, lt::settings_pack::enable_os_cache);
	// The default UDP buffer is smaller than the 1 MiB uTP receive window, so bursts are dropped.
	s.set_int(lt::settings_pack::recv_socket_buffer_size, 4 * 1024 * 1024);
	s.set_int(lt::settings_pack::send_socket_buffer_size, 4 * 1024 * 1024);

	for (auto const& [name, value] : o.set) {
		int const key = lt::setting_by_name(name);
		if (key < 0) throw std::runtime_error("unknown setting " + name);
		switch (key & lt::settings_pack::type_mask) {
			case lt::settings_pack::string_type_base: s.set_str(key, value); break;
			case lt::settings_pack::int_type_base: s.set_int(key, std::stoi(value)); break;
			default: s.set_bool(key, value == "1" || value == "true");
		}
	}

	if (o.io == "pread") p.disk_io_constructor = lt::pread_disk_io_constructor;
	else if (o.io == "mmap") p.disk_io_constructor = lt::mmap_disk_io_constructor;
	else if (o.io == "posix") p.disk_io_constructor = lt::posix_disk_io_constructor;
	else if (o.io == "disabled") {
		// A pure network sink: nothing is stored, so pieces cannot be verified.
		p.disk_io_constructor = lt::disabled_disk_io_constructor;
		s.set_bool(lt::settings_pack::disable_hash_checks, true);
	}
	else if (o.io != "default") throw std::runtime_error("unknown --io " + o.io);
	lt::session ses(std::move(p));
	// By default peers on private addresses are exempt from rate limits, and the whole bench swarm is private.
	// Put every peer in the global class, which is the one the limits apply to.
	lt::ip_filter all_global;
	all_global.add_rule(lt::make_address_v4("0.0.0.0"), lt::make_address_v4("255.255.255.255")
		, 1u << static_cast<std::uint32_t>(lt::session::global_peer_class_id));
	ses.set_peer_class_filter(all_global);
	return ses;
}

lt::add_torrent_params load(std::string const& what, std::string const& dir)
{
	lt::add_torrent_params atp = what.rfind("magnet:", 0) == 0
		? lt::parse_magnet_uri(what) : lt::load_torrent_file(what);
	atp.save_path = dir;
	atp.flags &= ~(lt::torrent_flags::auto_managed | lt::torrent_flags::paused);
	atp.flags |= lt::torrent_flags::disable_pex; // the tracker decides who meets whom
	return atp;
}

// Returns true when the alert is an error that should end the run.
bool is_fatal(lt::alert const* a)
{
	if (lt::alert_cast<lt::torrent_error_alert>(a) || lt::alert_cast<lt::file_error_alert>(a)
		|| lt::alert_cast<lt::listen_failed_alert>(a) || lt::alert_cast<lt::metadata_failed_alert>(a))
	{
		std::cerr << "ERROR: " << a->message() << std::endl;
		return true;
	}
	if (lt::alert_cast<lt::hash_failed_alert>(a) || lt::alert_cast<lt::tracker_error_alert>(a))
		std::cerr << "WARN: " << a->message() << std::endl;
	return false;
}

// One JSON line with every non-zero uTP counter of the session.
void print_utp_stats(lt::session& ses)
{
	ses.post_session_stats();
	for (int i = 0; i < 100; ++i) {
		ses.wait_for_alert(50ms);
		std::vector<lt::alert*> alerts;
		ses.pop_alerts(&alerts);
		for (auto const* a : alerts) {
			auto const* st = lt::alert_cast<lt::session_stats_alert>(a);
			if (!st) continue;
			std::cout << "{\"event\":\"utp_stats\"";
			for (auto const& m : lt::session_stats_metrics()) {
				std::string const name = m.name;
				auto const v = st->counters()[m.value_index];
				if (name.rfind("utp.", 0) == 0 && v != 0) std::cout << ",\"" << name.substr(4) << "\":" << v;
			}
			std::cout << "}" << std::endl;
			return;
		}
	}
}

// One JSON line per second with the state of every peer connection.
struct tracer
{
	clk::time_point start = clk::now(), next = start;
	void operator()(lt::torrent_handle const& h)
	{
		if (clk::now() < next) return;
		next += 1s;
		std::vector<lt::peer_info> peers;
		h.get_peer_info(peers);
		for (auto const& p : peers)
		{
			char line[400];
			std::snprintf(line, sizeof(line), "{\"event\":\"trace\",\"t\":%.1f,\"down\":%lld,\"up\":%lld,"
				"\"read\":%d,\"write\":%d,\"pend_disk\":%d,\"sendbuf\":%d,\"used_send\":%d,\"recvbuf\":%d,"
				"\"rq_out\":%d,\"rq_in\":%d,\"rtt\":%d}",
				std::chrono::duration<double>(clk::now() - start).count(),
				static_cast<long long>(p.total_download), static_cast<long long>(p.total_upload),
				int(static_cast<std::uint8_t>(p.read_state)), int(static_cast<std::uint8_t>(p.write_state)),
				p.pending_disk_bytes, p.send_buffer_size, p.used_send_buffer, p.receive_buffer_size,
				p.download_queue_length, p.upload_queue_length, p.rtt);
			std::cout << line << std::endl;
		}
	}
};

int cmd_make(std::vector<std::string> const& args)
{
	if (args.size() < 5) throw std::runtime_error("make <v1|v2|hybrid> <path> <out> <tracker> [piece-KiB]");
	std::string const& mode = args[1];
	std::string const path = fs::absolute(args[2]).string();
	lt::create_flags_t flags{};
	if (mode == "v1") flags = lt::create_torrent::v1_only;
	else if (mode == "v2") flags = lt::create_torrent::v2_only;
	else if (mode != "hybrid") throw std::runtime_error("mode must be v1, v2 or hybrid");
	int const piece = args.size() > 5 ? std::stoi(args[5]) * 1024 : 1024 * 1024;

	lt::create_torrent t(lt::list_files(path, flags), piece, flags);
	t.add_tracker(args[4]);
	lt::set_piece_hashes(t, fs::path(path).parent_path().string());
	std::vector<char> const buf = t.generate_buf();
	std::ofstream out(args[3], std::ios::binary);
	out.exceptions(std::ios::failbit | std::ios::badbit);
	out.write(buf.data(), std::streamsize(buf.size()));
	out.close();

	lt::add_torrent_params const atp = lt::load_torrent_file(args[3]);
	auto const ih = atp.ti->info_hashes();
	std::cout << "{\"v1\":" << (ih.has_v1() ? "true" : "false")
		<< ",\"v2\":" << (ih.has_v2() ? "true" : "false")
		<< ",\"pieces\":" << atp.ti->num_pieces()
		<< ",\"magnet\":\"" << lt::make_magnet_uri(atp) << "\"}" << std::endl;
	return 0;
}

int cmd_seed(std::vector<std::string> const& args)
{
	if (args.size() < 3) throw std::runtime_error("seed <file.torrent> <save-dir> [options]");
	options const o = parse_options(args, 3);
	lt::session ses = make_session(o);
	lt::add_torrent_params atp = load(args[1], args[2]);
	atp.flags |= lt::torrent_flags::seed_mode;
	lt::torrent_handle const h = ses.add_torrent(std::move(atp));
	std::cout << "{\"event\":\"seeding\"}" << std::endl;
	std::int64_t const size = h.torrent_file()->total_size();
	bool sending = false, sent_all = false;
	tracer trace;
	while (!g_stop) {
		ses.wait_for_alert(sent_all ? 500ms : 20ms);
		if (o.trace) trace(h);
		std::int64_t const sent = sent_all ? 0 : h.status({}).total_payload_upload;
		if (!sent_all && sent >= size) {
			sent_all = true;
			std::cout << "{\"event\":\"sent_all\"}" << std::endl;
			if (o.stats) { print_utp_stats(ses); continue; }
		}
		if (!sending && sent > 0) {
			sending = true;
			std::cout << "{\"event\":\"first_upload\"}" << std::endl;
		}
		std::vector<lt::alert*> alerts;
		ses.pop_alerts(&alerts);
		for (auto const* a : alerts) if (is_fatal(a)) return 1;
	}
	return 0;
}

int cmd_get(std::vector<std::string> const& args)
{
	if (args.size() < 3) throw std::runtime_error("get <torrent|magnet> <save-dir> [options]");
	options const o = parse_options(args, 3);
	lt::session ses = make_session(o);
	lt::add_torrent_params atp = load(args[1], args[2]);
	if (o.sequential) atp.flags |= lt::torrent_flags::sequential_download;

	auto const start = clk::now();
	auto secs = [&] { return std::chrono::duration<double>(clk::now() - start).count(); };
	double t_meta = -1, t_piece = -1, t_window = -1, t_seek = -1;

	std::set<lt::piece_index_t> have, pending;
	// Payload per transport, sampled while downloading because peers disconnect at the end.
	std::map<std::string, std::int64_t> per_peer[2];
	auto next_sample = clk::now();
	tracer trace;
	lt::torrent_handle h = ses.add_torrent(std::move(atp));
	bool const watching = o.watch_pct >= 0;
	bool seeked = false;

	// Ask for the window the player would need, as if the user jumped to watch_pct.
	auto seek = [&] {
		auto const ti = h.torrent_file();
		if (!ti) return;
		int const n = ti->num_pieces();
		int const from = std::clamp(int(std::int64_t(n) * o.watch_pct / 100), 0, n - 1);
		int const to = std::min(from + o.window, n);
		t_seek = secs();
		for (int i = from; i < to; ++i) {
			lt::piece_index_t const p(i);
			if (!have.count(p)) pending.insert(p);
			if (o.deadline) h.set_piece_deadline(p, 100 * (i - from));
		}
		if (pending.empty()) t_window = secs();
		seeked = true;
	};

	while (!g_stop) {
		ses.wait_for_alert(20ms);
		std::vector<lt::alert*> alerts;
		ses.pop_alerts(&alerts);
		bool finished = false;
		for (auto const* a : alerts) {
			if (is_fatal(a)) return 1;
			if (lt::alert_cast<lt::metadata_received_alert>(a)) t_meta = secs();
			else if (auto const* p = lt::alert_cast<lt::piece_finished_alert>(a)) {
				if (t_piece < 0) t_piece = secs();
				have.insert(p->piece_index);
				if (pending.erase(p->piece_index) && pending.empty()) t_window = secs();
			}
			else if (lt::alert_cast<lt::torrent_finished_alert>(a)) finished = true;
		}
		if (o.trace) trace(h);
		if (o.stats && clk::now() >= next_sample) {
			next_sample = clk::now() + 200ms;
			std::vector<lt::peer_info> peers;
			h.get_peer_info(peers);
			for (auto const& p : peers) {
				bool const utp = bool(p.flags & lt::peer_info::utp_socket);
				per_peer[utp][p.remote_endpoint().address().to_string() + ":" + std::to_string(p.remote_endpoint().port())] = p.total_download;
			}
		}
		if (watching && !seeked && secs() >= o.seek_after) seek();
		bool const stop_at_window = watching && t_window >= 0;
		if (!finished && !stop_at_window) continue;

		double const total = secs();
		lt::torrent_status const st = h.status();
		char line[512];
		std::snprintf(line, sizeof(line),
			"{\"event\":\"done\",\"lt\":\"%s\",\"io\":\"%s\",\"seconds\":%.3f,\"bytes\":%lld,"
			"\"metadata_s\":%.3f,\"first_piece_s\":%.3f,\"window_s\":%.3f,\"failed_bytes\":%lld,\"uploaded\":%lld}",
			lt::version(), o.io.c_str(), total, static_cast<long long>(st.total_wanted_done),
			t_meta, t_piece, t_window < 0 ? -1 : t_window - t_seek,
			static_cast<long long>(st.total_failed_bytes), static_cast<long long>(st.total_payload_upload));
		std::cout << line << std::endl;
		if (o.stats) {
			std::int64_t sum[2] = {0, 0};
			for (int i = 0; i < 2; ++i) for (auto const& [ip, n] : per_peer[i]) sum[i] += n;
			std::cout << "{\"event\":\"transport\",\"tcp_mb\":" << sum[0] / 1048576
				<< ",\"utp_mb\":" << sum[1] / 1048576 << "}" << std::endl;
			print_utp_stats(ses);
		}
		if (!o.linger) return 0;
		while (!g_stop) std::this_thread::sleep_for(50ms);
	}
	return g_stop && o.linger ? 0 : 2;
}

// Resident memory and CPU time of this process, from /proc. Returns zeros elsewhere.
struct usage { double rss_mb = 0, cpu_s = 0; };
usage self_usage()
{
	usage u;
#ifdef __linux__
	std::ifstream statm("/proc/self/statm");
	long long total = 0, resident = 0;
	statm >> total >> resident;
	u.rss_mb = double(resident) * double(sysconf(_SC_PAGESIZE)) / (1024 * 1024);
	timespec ts{};
	clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &ts);
	u.cpu_s = double(ts.tv_sec) + double(ts.tv_nsec) / 1e9;
#endif
	return u;
}

int cmd_many(std::vector<std::string> const& args)
{
	if (args.size() < 2) throw std::runtime_error("many <count> [options]");
	int const count = std::stoi(args[1]);
	options const o = parse_options(args, 2);

	// 64 MiB, 64 pieces each. The files do not exist; seed mode only looks at them when a peer asks.
	std::mt19937_64 rng(1);
	std::vector<lt::add_torrent_params> all;
	for (int i = 0; i < count; ++i) {
		std::vector<lt::create_file_entry> files;
		files.emplace_back("fake-" + std::to_string(i) + ".bin", 64 * 1024 * 1024);
		lt::create_torrent t(std::move(files), 1024 * 1024, lt::create_torrent::v1_only);
		for (lt::piece_index_t p(0); p < t.end_piece(); ++p) {
			lt::sha1_hash h;
			for (auto& b : h) b = std::uint8_t(rng());
			t.set_hash(p, h);
		}
		lt::add_torrent_params atp = lt::load_torrent_buffer(t.generate_buf());
		atp.save_path = "/tmp";
		atp.flags &= ~(lt::torrent_flags::auto_managed | lt::torrent_flags::paused);
		atp.flags |= lt::torrent_flags::seed_mode;
		all.push_back(std::move(atp));
	}

	lt::session ses = make_session(o);
	usage const before = self_usage();
	auto const start = clk::now();
	for (auto& atp : all) ses.async_add_torrent(std::move(atp));
	all.clear();

	// Waits for one alert type; returns how many torrents the matching alerts covered.
	auto since = [](clk::time_point t) { return std::chrono::duration<double>(clk::now() - t).count(); };
	int added = 0;
	while (added < count && !g_stop) {
		ses.wait_for_alert(100ms);
		std::vector<lt::alert*> alerts;
		ses.pop_alerts(&alerts);
		for (auto const* a : alerts) {
			if (is_fatal(a)) return 1;
			if (lt::alert_cast<lt::add_torrent_alert>(a)) ++added;
		}
	}
	double const add_s = since(start);
	std::this_thread::sleep_for(5s);

	// What a UI does: ask for changed torrents; and the worst case, the status of every torrent.
	auto const t_all = clk::now();
	std::size_t const n = ses.get_torrent_status([](lt::torrent_status const&) { return true; }).size();
	double const full_ms = since(t_all) * 1000;

	usage const idle0 = self_usage();
	std::this_thread::sleep_for(10s);
	usage const idle1 = self_usage();
	std::printf("{\"event\":\"many\",\"torrents\":%zu,\"add_s\":%.3f,\"full_status_ms\":%.1f,\"rss_mb\":%.1f,"
		"\"rss_before_mb\":%.1f,\"idle_cpu_pct\":%.2f}\n", n, add_s, full_ms, idle1.rss_mb, before.rss_mb,
		(idle1.cpu_s - idle0.cpu_s) / 10 * 100);
	return 0;
}

} // namespace

int main(int argc, char** argv) try
{
	std::signal(SIGINT, on_signal);
	std::signal(SIGTERM, on_signal);
	std::vector<std::string> const args(argv + 1, argv + argc);
	if (!args.empty() && args[0] == "make") return cmd_make(args);
	if (!args.empty() && args[0] == "seed") return cmd_seed(args);
	if (!args.empty() && args[0] == "many") return cmd_many(args);
	if (!args.empty() && args[0] == "get") return cmd_get(args);
	std::cerr << "usage: tc make|seed|many|get ... (libtorrent " << lt::version() << ")\n";
	return 64;
}
catch (std::exception const& e)
{
	std::cerr << "ERROR: " << e.what() << std::endl;
	return 1;
}

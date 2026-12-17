#include "engine.hpp"
#include "health.hpp"
#include "ip_list.hpp"

#include <libtorrent/alert_types.hpp>
#include <libtorrent/announce_entry.hpp>
#include <libtorrent/file_storage.hpp>
#include <libtorrent/load_torrent.hpp>
#include <libtorrent/magnet_uri.hpp>
#include <libtorrent/peer_info.hpp>
#include <libtorrent/read_resume_data.hpp>
#include <libtorrent/session_params.hpp>
#include <libtorrent/session_stats.hpp>
#include <libtorrent/torrent_info.hpp>
#include <libtorrent/version.hpp>
#include <libtorrent/write_resume_data.hpp>

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <sstream>

using namespace std::chrono_literals;
using clk = std::chrono::steady_clock;

namespace {

// The database id travels with the torrent as libtorrent's user data pointer.
struct id_tag {};
lt::client_data_t to_userdata(std::int64_t id) { return lt::client_data_t(reinterpret_cast<id_tag*>(static_cast<std::intptr_t>(id))); }
std::int64_t to_id(lt::client_data_t const& d) { return static_cast<std::int64_t>(reinterpret_cast<std::intptr_t>(d.get<id_tag>())); }

template <typename T>
std::string printed(T const& v) { std::ostringstream s; s << v; return s.str(); }

std::tm local_time()
{
	std::time_t const now = std::time(nullptr);
	std::tm tm{};
#ifdef _WIN32
	localtime_s(&tm, &now);
#else
	localtime_r(&now, &tm);
#endif
	return tm;
}

// Milliseconds between the deadlines of neighbouring pieces. With a small value libtorrent works on all of them at once,
// and the first one is late.
constexpr int piece_interval = 1000;

constexpr lt::torrent_flags_t user_paused(lt::torrent_flags_t flags)
{
	// Torrents that wait for their turn are paused too, but stay auto-managed.
	return (flags & lt::torrent_flags::auto_managed) ? lt::torrent_flags_t{} : flags & lt::torrent_flags::paused;
}

char const* state_name(lt::torrent_status const& s, bool const stopped, bool const on_disk)
{
	if (s.errc) return "error";
	if (s.is_finished && s.total_payload_download > 0 && !on_disk) return "downloading";
	if (s.state == lt::torrent_status::checking_resume_data || s.state == lt::torrent_status::checking_files) return "checking";
	if (user_paused(s.flags)) return "paused";
	if (stopped || (s.flags & lt::torrent_flags::paused)) return "queued";
	switch (s.state)
	{
		case lt::torrent_status::downloading_metadata: return "metadata";
		case lt::torrent_status::finished: return "finished"; // all wanted files, but not the whole torrent
		case lt::torrent_status::seeding: return "seeding";
		default: return "downloading";
	}
}

} // namespace

engine::engine(store& db, std::string const& default_download_dir, json::object const& overrides)
	: m_db(db)
	, m_settings([&] {
		auto const saved = db.get("settings");
		return saved ? json::parse(std::string_view(saved->data(), saved->size())).as_object() : json::object{};
	}(), default_download_dir)
{
	m_settings.patch(overrides);
	lt::session_params params;
	if (auto const state = db.get("session_state"))
	{
		// A damaged DHT state only costs a slower start.
		try { params = lt::read_session_params(*state, lt::session_handle::save_dht_state); }
		catch (std::exception const& e) { log("warn", "ignoring the saved DHT state", {{"error", e.what()}}); }
	}
	m_mode = m_settings.mode(local_time());
	if (std::string const name = m_settings.text("network_interface"); !name.empty())
	{
		m_interface = find_interface(name);
		m_offline = m_interface.addresses.empty();
		if (m_offline) log("warn", "waiting for the network adapter", {{"name", name}});
	}
	params.settings = pack();
	m_session = std::make_unique<lt::session>(std::move(params));
	m_default_classes = m_session->get_peer_class_filter();
	apply_peer_classes();
	if (m_mode == 2 || m_offline) m_session->pause();
	if (std::string const file = m_settings.text("ip_filter_file"); !file.empty())
	{
		try
		{
			auto const list = read_ip_list(file);
			m_session->set_ip_filter(list.filter);
			m_ip_rules = list.rules;
		}
		catch (api_error const& e) { log("error", "the IP filter is NOT active", {{"error", e.what()}}); }
	}
	load();
	m_thread = std::thread([this] { run(); });
}

engine::~engine() { stop(); }

void engine::load()
{
	std::map<std::int64_t, entry> entries;
	int rechecking = 0;
	for (auto& row : m_db.torrents())
	{
		lt::error_code ec;
		lt::add_torrent_params atp = lt::read_resume_data(row.resume, ec);
		if (ec)
		{
			// Keep the row: the user may want to recover it.
			log("error", "cannot read a saved torrent", {{"id", row.id}, {"error", ec.message()}});
			continue;
		}
		atp.userdata = to_userdata(row.id);
		atp.flags |= lt::torrent_flags::duplicate_is_error;
		if (row.dirty)
		{
			// The last run did not stop cleanly. Pieces may be on the disk that the resume data does not list, and after
			// a power cut also the other way round. Without this information libtorrent checks the files.
			atp.have_pieces.clear();
			atp.verified_pieces.clear();
			atp.unfinished_pieces.clear();
			atp.flags &= ~lt::torrent_flags::seed_mode;
			++rechecking;
		}
		m_session->async_add_torrent(std::move(atp));
		entry e;
		e.dirty = row.dirty;
		e.label = std::move(row.label);
		e.exempt = row.exempt;
		e.ratio_limit = row.ratio_limit;
		e.time_limit = row.time_limit;
		entries.emplace(row.id, std::move(e));
	}

	for (std::size_t seen = 0; seen < entries.size();)
	{
		m_session->wait_for_alert(1s);
		std::vector<lt::alert*> alerts;
		m_session->pop_alerts(&alerts);
		for (auto* a : alerts)
		{
			auto const* added = lt::alert_cast<lt::add_torrent_alert>(a);
			if (!added)
			{
				handle(a);
				continue;
			}
			++seen;
			std::int64_t const id = to_id(added->params.userdata);
			if (added->error)
			{
				log("error", "cannot load a torrent", {{"id", id}, {"error", added->error.message()}});
				continue;
			}
			entry e = std::move(entries.at(id));
			e.handle = added->handle;
			e.status = added->handle.status();
			e.updated = clk::now();
			std::lock_guard const lock(m_mutex);
			m_torrents.emplace(id, std::move(e));
		}
	}
	log("info", "torrents loaded", {{"count", entries.size()}, {"rechecking", rechecking}});
}

void engine::stop()
{
	if (m_stopped) return;
	m_stopped = true;
	m_stop = true;
	m_thread.join();

	m_session->pause();
	std::vector<lt::torrent_handle> handles, unfinished;
	{
		std::lock_guard const lock(m_mutex);
		m_readers.clear(); // they belong to connections that have ended
		for (auto const& [id, e] : m_torrents)
		{
			handles.push_back(e.handle);
			if (e.status.has_metadata && !e.status.is_finished) unfinished.push_back(e.handle);
		}
	}
	auto const deadline = clk::now() + 30s;
	m_outstanding_flush = 0;
	// Blocks of incomplete pieces only count in the resume data once they are on the disk.
	for (auto const& h : unfinished)
	{
		h.flush_cache();
		++m_outstanding_flush;
	}
	drain(m_outstanding_flush, deadline);
	for (auto const& h : handles) request_resume(h);
	drain(m_outstanding_resume, deadline);
	bool const complete = m_outstanding_resume == 0;
	m_db.set("session_state", lt::write_session_params_buf(
		m_session->session_state(lt::session_handle::save_dht_state), lt::session_handle::save_dht_state));
	m_session.reset(); // waits until all blocks are written
	if (complete) m_db.clear_all_dirty();
	else log("warn", "not all torrents could be saved, they will be checked at the next start");
	log("info", "engine stopped");
}

void engine::drain(int& counter, clk::time_point const deadline)
{
	while (counter > 0 && clk::now() < deadline)
	{
		m_session->wait_for_alert(500ms);
		std::vector<lt::alert*> alerts;
		m_session->pop_alerts(&alerts);
		for (auto* a : alerts) handle(a);
	}
}

void engine::run()
{
	while (!m_stop)
	{
		try
		{
			m_session->wait_for_alert(200ms);
			std::vector<lt::alert*> alerts;
			m_session->pop_alerts(&alerts);
			for (auto* a : alerts) handle(a);
			if (clk::now() >= m_next_tick)
			{
				m_next_tick = clk::now() + 1s;
				tick();
			}
		}
		catch (std::exception const& e) { log("error", "alert loop", {{"error", e.what()}}); }
	}
}

void engine::request_resume(lt::torrent_handle const& h)
{
	try
	{
		h.save_resume_data(lt::torrent_handle::save_info_dict | lt::torrent_handle::only_if_modified);
		++m_outstanding_resume;
	}
	catch (lt::system_error const&) {} // removed in the meantime
}

void engine::handle(lt::alert* a)
{
	if (auto const* r = lt::alert_cast<lt::save_resume_data_alert>(a))
	{
		--m_outstanding_resume;
		// params.userdata is not filled in here. An invalid handle means that the torrent has been removed.
		if (r->handle.is_valid()) m_db.update_resume(to_id(r->handle.userdata()), lt::write_resume_data_buf(r->params));
	}
	else if (auto const* f = lt::alert_cast<lt::save_resume_data_failed_alert>(a))
	{
		--m_outstanding_resume;
		if (f->error != lt::errors::resume_data_not_modified)
			log("warn", "cannot save resume data", {{"detail", f->message()}});
	}
	else if (auto const* c = lt::alert_cast<lt::cache_flushed_alert>(a))
	{
		--m_outstanding_flush; // only stop() counts
		if (m_stopped || !c->handle.is_valid()) return;
		std::int64_t const id = to_id(c->handle.userdata());
		auto const s = c->handle.status(lt::torrent_handle::query_name);
		{
			std::lock_guard const lock(m_mutex);
			auto const i = m_torrents.find(id);
			if (i == m_torrents.end() || i->second.on_disk || !s.is_finished) return;
			i->second.on_disk = true;
			m_changed.insert(id);
		}
		// Also reached when a complete torrent is loaded; only a download of this session is news.
		if (s.total_payload_download > 0) notice("finished", id, s.name);
	}
	else if (auto const* u = lt::alert_cast<lt::state_update_alert>(a))
	{
		std::vector<std::int64_t> newly_dirty;
		{
			std::lock_guard const lock(m_mutex);
			for (auto const& st : u->status)
			{
				if (!st.handle.is_valid()) continue;
				auto const i = m_torrents.find(to_id(st.handle.userdata()));
				if (i == m_torrents.end()) continue;
				i->second.status = st;
				i->second.updated = clk::now();
				if (!st.is_finished) i->second.on_disk = false;
				m_changed.insert(i->first);
				if (!i->second.dirty && !st.is_finished && st.total_payload_download > 0)
				{
					i->second.dirty = true;
					newly_dirty.push_back(i->first);
				}
			}
		}
		for (auto const id : newly_dirty) m_db.set_dirty(id, true);
	}
	else if (auto const* rp = lt::alert_cast<lt::read_piece_alert>(a))
	{
		if (!rp->handle.is_valid()) return; // remove() has told the readers
		std::vector<piece_handler> readers;
		{
			std::lock_guard const lock(m_mutex);
			auto const i = m_readers.find({to_id(rp->handle.userdata()), static_cast<int>(rp->piece)});
			if (i == m_readers.end()) return;
			readers = std::move(i->second);
			m_readers.erase(i);
		}
		if (rp->error == boost::system::errc::operation_canceled)
		{
			// begin_reading() has cleared all deadlines. The readers still want it.
			auto const piece = static_cast<int>(rp->piece);
			std::int64_t const id = to_id(rp->handle.userdata());
			for (auto& reader : readers) read_piece(id, piece, std::move(reader));
			return;
		}
		if (rp->error) log("warn", "cannot read a piece", {{"detail", rp->message()}});
		for (auto const& reader : readers) reader(rp->error ? piece_data{} : piece_data{rp->buffer, rp->size});
	}
	else if (auto const* m = lt::alert_cast<lt::metadata_received_alert>(a)) request_resume(m->handle);
	else if (auto const* t = lt::alert_cast<lt::torrent_finished_alert>(a))
	{
		request_resume(t->handle);
		if (t->handle.is_valid()) t->handle.flush_cache(); // answered by cache_flushed_alert
	}
	else if (auto const* p = lt::alert_cast<lt::torrent_paused_alert>(a)) request_resume(p->handle);
	else if (auto const* s = lt::alert_cast<lt::storage_moved_alert>(a)) request_resume(s->handle);
	else if (auto const* st = lt::alert_cast<lt::session_stats_alert>(a))
	{
		static int const recv = lt::find_metric_idx("net.recv_payload_bytes");
		static int const sent = lt::find_metric_idx("net.sent_payload_bytes");
		static int const nodes = lt::find_metric_idx("dht.dht_nodes");
		static int const peers = lt::find_metric_idx("peer.num_peers_connected");
		static int const queued = lt::find_metric_idx("disk.queued_disk_jobs");
		auto const counters = st->counters();
		double const dt = std::chrono::duration<double>(st->timestamp() - m_last_stats).count();
		{
			std::lock_guard const lock(m_mutex);
			if (m_last_stats != lt::time_point{} && dt > 0)
			{
				m_down_rate = std::int64_t(double(counters[recv] - m_last_recv) / dt);
				m_up_rate = std::int64_t(double(counters[sent] - m_last_sent) / dt);
			}
			m_dht_nodes = counters[nodes];
			m_peers = counters[peers];
			m_disk_queue = counters[queued];
		}
		m_last_recv = counters[recv];
		m_last_sent = counters[sent];
		m_last_stats = st->timestamp();
	}
	else if (auto const* l = lt::alert_cast<lt::listen_succeeded_alert>(a))
	{
		if (l->socket_type == lt::socket_type_t::tcp)
		{
			std::lock_guard const lock(m_mutex);
			m_listen_port = l->port;
		}
	}
	else if (lt::alert_cast<lt::listen_failed_alert>(a) || lt::alert_cast<lt::torrent_error_alert>(a)
		|| lt::alert_cast<lt::file_error_alert>(a) || lt::alert_cast<lt::storage_moved_failed_alert>(a)
		|| lt::alert_cast<lt::torrent_delete_failed_alert>(a) || lt::alert_cast<lt::metadata_failed_alert>(a)
		|| lt::alert_cast<lt::torrent_conflict_alert>(a) || lt::alert_cast<lt::alerts_dropped_alert>(a))
	{
		log("warn", a->what(), {{"detail", a->message()}});
		if (auto const* e = lt::alert_cast<lt::torrent_error_alert>(a); e && e->handle.is_valid())
			notice("error", to_id(e->handle.userdata()), e->handle.status(lt::torrent_handle::query_name).name);
	}
}

void engine::notice(char const* kind, std::int64_t id, std::string name)
{
	std::lock_guard const lock(m_mutex);
	m_notices.push_back({{"seq", ++m_notice_seq}, {"kind", kind}, {"id", id}, {"name", std::move(name)}});
	if (m_notices.size() > 200) m_notices.pop_front();
}

json::object engine::notices(std::int64_t after)
{
	std::lock_guard const lock(m_mutex);
	json::array items;
	for (auto const& n : m_notices)
		if (n.at("seq").as_int64() > after) items.push_back(n);
	return {{"last", m_notice_seq}, {"items", std::move(items)}};
}

// The caller holds m_settings_mutex, or is the constructor.
void engine::apply_peer_classes()
{
	if (!m_settings.flag("limit_local_peers"))
	{
		m_session->set_peer_class_filter(m_default_classes);
		return;
	}
	lt::ip_filter all_limited;
	std::uint32_t const global = 1u << static_cast<std::uint32_t>(lt::session::global_peer_class_id);
	all_limited.add_rule(lt::make_address("0.0.0.0"), lt::make_address("255.255.255.255"), global);
	all_limited.add_rule(lt::make_address("::"), lt::make_address("ffff:ffff:ffff:ffff:ffff:ffff:ffff:ffff"), global);
	m_session->set_peer_class_filter(all_limited);
}

// The caller holds m_settings_mutex, or is the constructor.
lt::settings_pack engine::pack()
{
	auto p = m_settings.pack(m_settings.mode(local_time()) == 1, m_interface.addresses.empty() ? "" : m_interface.device);
	// Seconds of requests that every peer has in its queue. libtorrent only sends urgent requests to peers with less than two
	// seconds, so with the usual three a viewer waits for everything else first (20 s instead of 2 with one slow seeder).
	std::lock_guard const lock(m_mutex);
	p.set_int(lt::settings_pack::request_queue_time, m_watching ? 1 : 3);
	return p;
}

json::array engine::interfaces()
{
	json::array a;
	for (auto const& n : net_interfaces())
		a.push_back(json::object{{"name", n.name}, {"up", !n.addresses.empty()}, {"addresses", json::array(n.addresses.begin(), n.addresses.end())}});
	return a;
}

// libtorrent binds its sockets to the adapter, so nothing leaks in the second before this notices that a VPN is down.
void engine::apply_interface()
{
	std::lock_guard const lock(m_settings_mutex);
	std::string const name = m_settings.text("network_interface");
	net_interface now = name.empty() ? net_interface{} : find_interface(name);
	bool const offline = !name.empty() && now.addresses.empty();
	if (offline == m_offline && now.name == m_interface.name && now.device == m_interface.device && now.addresses == m_interface.addresses) return;
	m_interface = std::move(now);
	if (offline) m_session->pause();
	m_session->apply_settings(pack());
	m_session->reopen_network_sockets(lt::session_handle::reopen_map_ports);
	if (!offline && m_mode != 2) m_session->resume();
	if (!name.empty())
		log(offline ? "warn" : "info", offline ? "the network adapter is gone, waiting for it" : "using the network adapter", {{"name", name}});
	std::lock_guard const inner(m_mutex);
	m_offline = offline;
	if (offline) m_listen_port = 0;
	for (auto const& [id, e] : m_torrents) m_changed.insert(id);
}

void engine::apply_schedule()
{
	std::lock_guard const lock(m_settings_mutex);
	int const mode = m_settings.mode(local_time());
	if (mode == m_mode) return;
	m_session->apply_settings(pack());
	if (mode == 2) m_session->pause();
	else if (m_mode == 2 && !m_offline) m_session->resume();
	log("info", "speed mode", {{"mode", mode}});
	std::lock_guard const inner(m_mutex);
	m_mode = mode;
	for (auto const& [id, e] : m_torrents) m_changed.insert(id); // their state may read differently now
}

std::int64_t engine::seeding_time(entry const& e) const
{
	auto seeding = std::chrono::duration_cast<std::chrono::seconds>(e.status.finished_duration);
	// A torrent without traffic sends no updates, so add the time since the last one.
	if (e.status.is_finished && !(e.status.flags & lt::torrent_flags::paused) && m_mode != 2 && !m_offline)
		seeding += std::chrono::duration_cast<std::chrono::seconds>(clk::now() - e.updated);
	return seeding.count();
}

void engine::apply_seed_limits()
{
	std::int64_t all_ratio = 0, all_minutes = 0;
	{
		std::lock_guard const lock(m_settings_mutex);
		all_ratio = m_settings.integer("seed_ratio_limit");
		all_minutes = m_settings.integer("seed_time_limit");
	}
	std::vector<std::pair<std::int64_t, lt::torrent_handle>> reached;
	{
		std::lock_guard const lock(m_mutex);
		for (auto const& [id, e] : m_torrents)
		{
			auto const& s = e.status;
			std::int64_t const ratio = e.ratio_limit == -2 ? all_ratio : e.ratio_limit, minutes = e.time_limit == -2 ? all_minutes : e.time_limit;
			if (ratio <= 0 && minutes <= 0) continue;
			if (!s.is_finished || !s.has_metadata || e.exempt || user_paused(s.flags)) continue;
			// An own torrent was never downloaded; then its size counts.
			std::int64_t const base = std::max<std::int64_t>(s.all_time_download, s.total_wanted);
			if ((ratio > 0 && base > 0 && double(s.all_time_upload) * 100 >= double(ratio) * double(base))
				|| (minutes > 0 && seeding_time(e) >= minutes * 60))
				reached.emplace_back(id, e.handle);
		}
	}
	for (auto const& [id, h] : reached)
	{
		h.unset_flags(lt::torrent_flags::auto_managed);
		h.pause(lt::torrent_handle::graceful_pause);
		log("info", "seed limit reached", {{"id", id}});
	}
}

namespace {
std::chrono::seconds health_interval()
{
	static auto const seconds = [] {
		char const* const text = std::getenv("TC_HEALTH_SECONDS"); // for the tests
		return text ? std::chrono::seconds(std::max(1, std::atoi(text))) : std::chrono::seconds(600);
	}();
	return seconds;
}
} // namespace

// One line every ten minutes: enough to see in the log of a few days whether something grows.
void engine::log_health()
{
	process_usage const u = measure_process();
	json::object fields{{"memory_mb", u.memory < 0 ? json::value(nullptr) : json::value(std::int64_t(u.memory / (1024 * 1024)))},
		{"handles", u.handles}, {"threads", u.threads}, {"cpu_s", std::int64_t(u.cpu_seconds)}};
	{
		std::lock_guard const lock(m_mutex);
		std::int64_t active = 0;
		for (auto const& [id, e] : m_torrents)
			if (!(e.status.flags & lt::torrent_flags::paused)) ++active;
		fields["torrents"] = m_torrents.size();
		fields["running"] = active;
		fields["peers"] = m_peers;
		fields["download_kib_s"] = m_down_rate / 1024;
		fields["upload_kib_s"] = m_up_rate / 1024;
		fields["dht_nodes"] = m_dht_nodes;
		fields["disk_queue"] = m_disk_queue;
		fields["readers"] = m_readers.size();
		fields["notices"] = m_notices.size();
	}
	log("info", "health", std::move(fields));
}

void engine::tick()
{
	publish();
	apply_interface();
	apply_schedule();
	apply_watching();
	apply_seed_limits();
	m_session->post_torrent_updates();
	m_session->post_session_stats();
	if (clk::now() >= m_next_health)
	{
		// The first one a minute after the start, when everything is loaded.
		bool const first = m_next_health == clk::time_point{};
		m_next_health = clk::now() + (first ? std::min<clk::duration>(health_interval(), 60s) : health_interval());
		if (!first) log_health();
	}
	if (clk::now() < m_next_save) return;
	m_next_save = clk::now() + 30s;

	std::vector<lt::torrent_handle> modified;
	std::vector<std::int64_t> clean;
	{
		std::lock_guard const lock(m_mutex);
		for (auto& [id, e] : m_torrents)
		{
			if (e.status.need_save_resume_data) modified.push_back(e.handle);
			// Finished for five minutes: the operating system has written the file and the resume data is saved.
			if (e.dirty && e.status.is_finished && e.status.finished_duration > 5min)
			{
				e.dirty = false;
				clean.push_back(id);
			}
		}
	}
	for (auto const& h : modified) request_resume(h);
	for (auto const id : clean) m_db.set_dirty(id, false);
}

void engine::publish()
{
	std::lock_guard const lock(m_mutex);
	if (!m_listeners.empty())
	{
		json::array changed, removed;
		for (auto const id : m_changed)
			if (auto const i = m_torrents.find(id); i != m_torrents.end()) changed.push_back(to_json(id, i->second));
		for (auto const id : m_removed) removed.push_back(id);
		std::string const message = to_text(json::object{{"type", "update"}, {"status", status_locked()},
			{"changed", std::move(changed)}, {"removed", std::move(removed)}});
		for (auto const& [token, l] : m_listeners) l(message);
	}
	m_changed.clear();
	m_removed.clear();
}

int engine::subscribe(listener l)
{
	// Under the lock, so that no update falls between the snapshot and the first message.
	std::lock_guard const lock(m_mutex);
	json::array torrents;
	for (auto const& [id, e] : m_torrents) torrents.push_back(to_json(id, e));
	l(to_text(json::object{{"type", "snapshot"}, {"status", status_locked()}, {"torrents", std::move(torrents)}}));
	m_listeners.emplace(++m_next_listener, std::move(l));
	return m_next_listener;
}

void engine::unsubscribe(int token)
{
	std::lock_guard const lock(m_mutex);
	m_listeners.erase(token);
}

engine::entry engine::find(std::int64_t id)
{
	std::lock_guard const lock(m_mutex);
	auto const i = m_torrents.find(id);
	if (i == m_torrents.end()) throw api_error(404, "not_found", "no such torrent");
	return i->second;
}

json::object engine::to_json(std::int64_t id, entry const& e) const
{
	auto const& s = e.status;
	std::int64_t const left = s.total_wanted - s.total_wanted_done;
	json::value const none = nullptr;
	json::object o;
	o["id"] = id;
	o["name"] = valid_utf8(s.name);
	o["state"] = state_name(s, m_mode == 2 || m_offline, e.on_disk);
	o["error"] = s.errc ? json::value(s.errc.message()) : none;
	o["info_hash_v1"] = s.info_hashes.has_v1() ? json::value(printed(s.info_hashes.v1)) : none;
	o["info_hash_v2"] = s.info_hashes.has_v2() ? json::value(printed(s.info_hashes.v2)) : none;
	o["save_path"] = s.save_path;
	o["label"] = e.label;
	o["has_metadata"] = s.has_metadata;
	o["progress"] = s.progress_ppm / 1e6;
	o["size"] = s.total_wanted;
	o["done"] = s.total_wanted_done;
	o["downloaded"] = s.all_time_download;
	o["uploaded"] = s.all_time_upload;
	o["download_rate"] = s.download_payload_rate;
	o["upload_rate"] = s.upload_payload_rate;
	o["eta"] = s.download_payload_rate > 0 && left > 0 ? json::value(left / s.download_payload_rate) : none;
	o["peers"] = s.num_peers;
	o["seeds"] = s.num_seeds;
	o["queue_position"] = static_cast<int>(s.queue_position);
	o["sequential"] = bool(s.flags & lt::torrent_flags::sequential_download);
	o["super_seeding"] = bool(s.flags & lt::torrent_flags::super_seeding);
	o["seed_ratio_limit"] = e.ratio_limit;
	o["seed_time_limit"] = e.time_limit;
	o["seeding_time"] = seeding_time(e);
	o["added_at"] = std::int64_t(s.added_time);
	o["completed_at"] = s.completed_time > 0 ? json::value(std::int64_t(s.completed_time)) : none;
	auto const last = std::max(s.last_download, s.last_upload); // on another clock; zero or less means never
	o["last_activity"] = last.time_since_epoch().count() > 0
		? std::int64_t(std::time(nullptr)) - std::chrono::duration_cast<std::chrono::seconds>(lt::clock_type::now() - last).count()
		: std::int64_t(s.added_time);
	return o;
}

json::object engine::status_locked() const
{
	json::object o;
	o["version"] = app_version;
	o["libtorrent"] = lt::version();
	o["torrents"] = m_torrents.size();
	o["download_rate"] = m_down_rate;
	o["upload_rate"] = m_up_rate;
	o["dht_nodes"] = m_dht_nodes;
	o["listen_port"] = m_listen_port;
	o["mode"] = m_mode == 0 ? "normal" : m_mode == 1 ? "limited" : "stopped";
	o["ip_filter_rules"] = m_ip_rules;
	o["offline"] = m_offline;
	return o;
}

json::object engine::status()
{
	std::lock_guard const lock(m_mutex);
	return status_locked();
}

json::array engine::list()
{
	std::lock_guard const lock(m_mutex);
	json::array a;
	for (auto const& [id, e] : m_torrents) a.push_back(to_json(id, e));
	return a;
}

json::object engine::get(std::int64_t id)
{
	entry e = find(id);
	e.status = e.handle.status();
	json::object o = to_json(id, e);
	o["download_limit"] = std::max(e.handle.download_limit(), 0);
	o["upload_limit"] = std::max(e.handle.upload_limit(), 0);
	return o;
}

lt::add_torrent_params engine::parse_source(json::object const& r)
{
	if (int(r.contains("magnet")) + int(r.contains("torrent")) + int(r.contains("url")) != 1)
		throw api_error(400, "invalid_request", "give exactly one of \"magnet\", \"torrent\" and \"url\"");
	std::string magnet = r.contains("magnet") ? text(r, "magnet") : "", body;
	if (r.contains("torrent")) body = decode_base64(text(r, "torrent"));
	if (r.contains("url"))
	{
		fetched got = fetch(text(r, "url"), fetch_via());
		magnet = std::move(got.magnet);
		body = std::move(got.body);
	}
	lt::error_code ec;
	lt::add_torrent_params atp = magnet.empty() && !r.contains("magnet") ? lt::load_torrent_buffer(body, ec, {}) : lt::parse_magnet_uri(magnet, ec);
	if (ec)
	{
		if (r.contains("url") && magnet.empty()) throw api_error(502, "invalid_torrent", "this address does not lead to a torrent file");
		throw api_error(400, r.contains("torrent") ? "invalid_torrent" : "invalid_magnet", ec.message());
	}
	return atp;
}

json::object engine::inspect(json::object const& r)
{
	only_keys(r, {"magnet", "torrent", "url"});
	lt::add_torrent_params const atp = parse_source(r);
	lt::info_hash_t const ih = atp.ti ? atp.ti->info_hashes() : atp.info_hashes;
	json::object o;
	o["name"] = atp.ti ? atp.ti->name() : atp.name;
	o["duplicate"] = m_session->find_torrent(ih.get_best()).is_valid();
	json::array files;
	std::int64_t size = 0;
	if (atp.ti)
	{
		auto const& fs = atp.ti->layout();
		for (auto const i : fs.file_range())
		{
			if (fs.pad_file_at(i)) continue;
			size += fs.file_size(i);
			files.push_back(json::object{{"index", static_cast<int>(i)}, {"path", fs.file_path(i)}, {"size", fs.file_size(i)}});
		}
	}
	o["size"] = atp.ti ? json::value(size) : json::value(nullptr); // a magnet link does not say
	o["files"] = std::move(files);
	return o;
}

json::object engine::add(json::object const& r, bool const complete)
{
	only_keys(r, {"magnet", "torrent", "url", "save_path", "paused", "sequential", "file_priorities", "label"});
	std::string const label = r.contains("label") ? text(r, "label") : "";
	lt::add_torrent_params atp = parse_source(r);
	{
		std::lock_guard const lock(m_settings_mutex);
		atp.save_path = r.contains("save_path") ? absolute_path(r, "save_path") : m_settings.download_dir();
		if (!m_settings.pex()) atp.flags |= lt::torrent_flags::disable_pex;
	}
	atp.flags |= lt::torrent_flags::duplicate_is_error | lt::torrent_flags::auto_managed;
	atp.flags &= ~lt::torrent_flags::paused;
	if (r.contains("paused") && boolean(r, "paused"))
	{
		atp.flags |= lt::torrent_flags::paused;
		atp.flags &= ~lt::torrent_flags::auto_managed;
	}
	if (r.contains("sequential") && boolean(r, "sequential")) atp.flags |= lt::torrent_flags::sequential_download;
	if (r.contains("file_priorities"))
	{
		if (!r.at("file_priorities").is_array()) throw api_error(400, "invalid_request", "file_priorities must be an array");
		for (auto const& v : r.at("file_priorities").get_array())
			atp.file_priorities.push_back(lt::download_priority_t(std::uint8_t(integer(v, "file_priorities", 0, 7))));
	}

	if (complete) atp.flags |= lt::torrent_flags::seed_mode;

	// The row comes first: a torrent that runs but is not stored would be lost at the next start.
	std::int64_t const id = m_db.insert_torrent(lt::write_resume_data_buf(atp), label);
	atp.userdata = to_userdata(id);
	lt::error_code ec;
	lt::torrent_handle const h = m_session->add_torrent(std::move(atp), ec);
	if (ec)
	{
		m_db.remove_torrent(id);
		if (ec == lt::errors::duplicate_torrent) throw api_error(409, "duplicate", "this torrent has already been added");
		throw api_error(400, "cannot_add", ec.message());
	}
	{
		entry e;
		e.handle = h;
		e.status = h.status();
		e.label = label;
		std::lock_guard const lock(m_mutex);
		m_torrents.emplace(id, std::move(e));
		m_changed.insert(id);
	}
	log("info", "torrent added", {{"id", id}});
	return get(id);
}

void engine::remove(std::int64_t id, bool delete_files)
{
	lt::torrent_handle h;
	{
		std::lock_guard const lock(m_mutex);
		auto const i = m_torrents.find(id);
		if (i == m_torrents.end()) throw api_error(404, "not_found", "no such torrent");
		h = i->second.handle;
		m_torrents.erase(i);
		m_changed.erase(id);
		m_removed.insert(id);
	}
	fail_readers(id);
	m_db.remove_torrent(id);
	m_session->remove_torrent(h, delete_files ? lt::session::delete_files : lt::remove_flags_t{});
	log("info", "torrent removed", {{"id", id}, {"delete_files", delete_files}});
}

json::object engine::patch(std::int64_t id, json::object const& r)
{
	only_keys(r, {"paused", "sequential", "super_seeding", "download_limit", "upload_limit", "queue", "save_path", "label", "seed_ratio_limit", "seed_time_limit"});
	entry const current = find(id);
	auto const h = current.handle;
	constexpr std::int64_t max = std::numeric_limits<int>::max();

	// Validate everything before the first change.
	std::string const queue = r.contains("queue") ? text(r, "queue") : "";
	if (r.contains("queue") && queue != "top" && queue != "up" && queue != "down" && queue != "bottom")
		throw api_error(400, "invalid_request", "queue must be top, up, down or bottom");
	std::string const path = r.contains("save_path") ? absolute_path(r, "save_path") : "";
	int const down = r.contains("download_limit") ? integer(r.at("download_limit"), "download_limit", 0, max) : -1;
	int const up = r.contains("upload_limit") ? integer(r.at("upload_limit"), "upload_limit", 0, max) : -1;
	bool const sequential = r.contains("sequential") && boolean(r, "sequential");
	bool const paused = r.contains("paused") && boolean(r, "paused");
	bool const super_seeding = r.contains("super_seeding") && boolean(r, "super_seeding");
	std::string const label = r.contains("label") ? text(r, "label") : "";

	std::int64_t const ratio_limit = r.contains("seed_ratio_limit") ? integer(r.at("seed_ratio_limit"), "seed_ratio_limit", -2, 1000000) : current.ratio_limit;
	std::int64_t const time_limit = r.contains("seed_time_limit") ? integer(r.at("seed_time_limit"), "seed_time_limit", -2, max) : current.time_limit;

	if (r.contains("seed_ratio_limit") || r.contains("seed_time_limit"))
	{
		m_db.set_seed_limits(id, ratio_limit, time_limit);
		std::lock_guard const lock(m_mutex);
		if (auto const i = m_torrents.find(id); i != m_torrents.end())
		{
			i->second.ratio_limit = ratio_limit;
			i->second.time_limit = time_limit;
			i->second.exempt = false;
		}
		m_changed.insert(id);
	}
	if (r.contains("label"))
	{
		m_db.set_label(id, label);
		std::lock_guard const lock(m_mutex);
		if (auto const i = m_torrents.find(id); i != m_torrents.end()) i->second.label = label;
		m_changed.insert(id);
	}
	if (r.contains("super_seeding"))
	{
		if (super_seeding) h.set_flags(lt::torrent_flags::super_seeding);
		else h.unset_flags(lt::torrent_flags::super_seeding);
	}
	if (r.contains("sequential"))
	{
		if (sequential) h.set_flags(lt::torrent_flags::sequential_download);
		else h.unset_flags(lt::torrent_flags::sequential_download);
	}
	if (down >= 0) h.set_download_limit(down);
	if (up >= 0) h.set_upload_limit(up);
	if (queue == "top") h.queue_position_top();
	else if (queue == "up") h.queue_position_up();
	else if (queue == "down") h.queue_position_down();
	else if (queue == "bottom") h.queue_position_bottom();
	if (!path.empty()) h.move_storage(path);
	if (r.contains("paused"))
	{
		if (paused)
		{
			h.unset_flags(lt::torrent_flags::auto_managed);
			h.pause(lt::torrent_handle::graceful_pause);
		}
		else
		{
			if (current.status.is_finished && !current.exempt)
			{
				// Otherwise a seed limit would stop it again at once.
				m_db.set_exempt(id, true);
				std::lock_guard const lock(m_mutex);
				if (auto const i = m_torrents.find(id); i != m_torrents.end()) i->second.exempt = true;
			}
			h.clear_error();
			h.set_flags(lt::torrent_flags::auto_managed);
			h.resume();
		}
	}
	return get(id);
}

void engine::recheck(std::int64_t id) { find(id).handle.force_recheck(); }
void engine::reannounce(std::int64_t id) { find(id).handle.force_reannounce(); }

json::array engine::files(std::int64_t id)
{
	auto const h = find(id).handle;
	auto const ti = h.torrent_file();
	json::array a;
	if (!ti) return a; // a magnet link without metadata yet
	auto const& fs = ti->layout();
	auto const done = h.file_progress();
	auto const priorities = h.get_file_priorities();
	for (auto const i : fs.file_range())
	{
		if (fs.pad_file_at(i)) continue;
		auto const n = std::size_t(static_cast<int>(i));
		json::object o;
		o["index"] = n;
		o["path"] = fs.file_path(i);
		o["size"] = fs.file_size(i);
		o["done"] = n < done.size() ? done[n] : 0;
		o["priority"] = n < priorities.size() ? int(static_cast<std::uint8_t>(priorities[n])) : 4;
		a.push_back(std::move(o));
	}
	return a;
}

void engine::patch_files(std::int64_t id, json::object const& r)
{
	only_keys(r, {"priorities"});
	auto const h = find(id).handle;
	auto const ti = h.torrent_file();
	if (!ti) throw api_error(409, "no_metadata", "the file list is not known yet");
	if (!r.contains("priorities") || !r.at("priorities").is_object())
		throw api_error(400, "invalid_request", "priorities must be an object of file index to priority");
	auto all = h.get_file_priorities();
	all.resize(std::size_t(ti->num_files()), lt::default_priority);
	for (auto const& kv : r.at("priorities").get_object())
	{
		std::string const key(kv.key());
		std::size_t index = all.size();
		if (!key.empty() && key.size() < 9 && key.find_first_not_of("0123456789") == std::string::npos) index = std::stoul(key);
		if (index >= all.size()) throw api_error(400, "invalid_request", "no file with index " + key);
		all[index] = lt::download_priority_t(std::uint8_t(integer(kv.value(), "priority", 0, 7)));
	}
	h.prioritize_files(all);
}

json::object engine::pieces(std::int64_t id)
{
	auto const h = find(id).handle;
	auto const ti = h.torrent_file();
	json::object o;
	o["count"] = ti ? ti->num_pieces() : 0;
	o["piece_size"] = ti ? ti->piece_length() : 0;
	auto const st = h.status(lt::torrent_handle::query_pieces);
	std::string bits;
	if (ti && !st.pieces.empty()) bits.assign(st.pieces.data(), std::size_t(st.pieces.num_bytes()));
	else if (ti && st.is_seeding) bits.assign(std::size_t(ti->num_pieces() + 7) / 8, '\xff');
	o["have"] = encode_base64(bits);
	return o;
}

engine::file_place engine::file(std::int64_t id, int index)
{
	auto const h = find(id).handle;
	auto const ti = h.torrent_file();
	if (!ti) throw api_error(409, "no_metadata", "the file list is not known yet");
	auto const& fs = ti->layout();
	lt::file_index_t const i(index);
	if (index < 0 || index >= fs.num_files() || fs.pad_file_at(i)) throw api_error(404, "not_found", "no such file");
	return {fs.file_path(i), '"' + printed(ti->info_hashes().get_best()) + "-" + std::to_string(index) + '"', fs.file_size(i),
		fs.file_offset(i), fs.piece_length()};
}

void engine::prepare_stream(std::int64_t id, int index)
{
	file_place const f = file(id, index);
	entry const e = find(id);
	if (e.status.is_seeding) return;
	lt::file_index_t const i(index);
	if (e.handle.file_priority(i) == lt::dont_download) e.handle.file_priority(i, lt::default_priority);
	if (e.status.flags & lt::torrent_flags::paused)
	{
		e.handle.clear_error();
		e.handle.set_flags(lt::torrent_flags::auto_managed);
		e.handle.queue_position_top(); // otherwise it could wait for other downloads
		e.handle.resume();
	}
	constexpr std::int64_t edge = 2 * 1024 * 1024;
	if (f.size == 0) return;
	auto const get = [&](std::int64_t from, std::int64_t to) {
		for (auto p = from / f.piece_length; p <= (to - 1) / f.piece_length; ++p)
			e.handle.set_piece_deadline(lt::piece_index_t(int(p)), 0);
	};
	get(f.offset, f.offset + std::min(edge, f.size));
	get(f.offset + std::max<std::int64_t>(f.size - edge, 0), f.offset + f.size);
}

lt::torrent_handle engine::handle_of(std::int64_t id)
{
	std::lock_guard const lock(m_mutex);
	auto const i = m_torrents.find(id);
	return i == m_torrents.end() ? lt::torrent_handle{} : i->second.handle;
}

void engine::fail_readers(std::int64_t id)
{
	std::vector<piece_handler> readers;
	{
		std::lock_guard const lock(m_mutex);
		for (auto i = m_readers.lower_bound({id, 0}); i != m_readers.end() && i->first.first == id; i = m_readers.erase(i))
			for (auto& r : i->second) readers.push_back(std::move(r));
	}
	for (auto const& r : readers) r({});
}

void engine::read_piece(std::int64_t id, int piece, piece_handler handler)
{
	{
		std::lock_guard const lock(m_mutex);
		m_readers[{id, piece}].push_back(std::move(handler));
	}
	ask_again(id, piece);
}

void engine::ask_again(std::int64_t id, int piece)
{
	// libtorrent answers with a read_piece_alert, at once when the piece is there.
	try { handle_of(id).set_piece_deadline(lt::piece_index_t(piece), 0, lt::torrent_handle::alert_when_available); }
	catch (lt::system_error const&) { fail_readers(id); }
}

void engine::apply_watching()
{
	std::lock_guard const lock(m_settings_mutex);
	{
		std::lock_guard const inner(m_mutex);
		if (m_watching == !m_expected.empty()) return;
		m_watching = !m_expected.empty();
	}
	m_session->apply_settings(pack());
}

void engine::begin_reading(std::int64_t id, int piece)
{
	// Usually the viewer has jumped. Without this, requests for the old position would use the bandwidth for seconds.
	auto const h = handle_of(id);
	std::vector<int> others;
	{
		std::lock_guard const lock(m_mutex);
		for (auto i = m_expected.lower_bound({id, 0}); i != m_expected.end() && i->first.first == id; ++i) others.push_back(i->first.second);
	}
	try
	{
		if (h.have_piece(lt::piece_index_t(piece))) return;
		h.clear_piece_deadlines(); // readers that wait for one of them ask again, see handle()
		for (int const p : others) h.piece_priority(lt::piece_index_t(p), lt::default_priority); // clearing has made it low
		h.set_piece_deadline(lt::piece_index_t(piece), 0); // the first one after clearing makes libtorrent cancel all requests
	}
	catch (lt::system_error const&) {}
}

void engine::expect_pieces(std::int64_t id, int from, int to, int now)
{
	auto const h = handle_of(id);
	{
		std::lock_guard const lock(m_mutex);
		for (int p = from; p < to; ++p) ++m_expected[{id, p}];
	}
	apply_watching(); // tick() ends it
	try { for (int p = from; p < to; ++p) h.set_piece_deadline(lt::piece_index_t(p), piece_interval * (p - now)); }
	catch (lt::system_error const&) {}
}

void engine::forget_pieces(std::int64_t id, int index, int from, int to)
{
	std::vector<lt::piece_index_t> dropped;
	{
		std::lock_guard const lock(m_mutex);
		for (int p = from; p < to; ++p)
		{
			auto const i = m_expected.find({id, p});
			if (i == m_expected.end() || --i->second > 0) continue;
			m_expected.erase(i);
			dropped.emplace_back(p);
		}
	}
	if (dropped.empty()) return;
	try
	{
		auto const h = handle_of(id);
		auto const priority = h.file_priority(lt::file_index_t(index));
		for (auto const p : dropped)
		{
			if (h.have_piece(p)) continue;
			h.reset_piece_deadline(p); // leaves the piece with a low priority
			h.piece_priority(p, priority);
		}
	}
	catch (lt::system_error const&) {}
}

json::array engine::peers(std::int64_t id)
{
	std::vector<lt::peer_info> peers;
	find(id).handle.get_peer_info(peers);
	json::array a;
	for (auto const& p : peers)
	{
		json::object o;
		o["address"] = printed(p.remote_endpoint());
		o["client"] = p.client;
		o["progress"] = p.progress_ppm / 1e6;
		o["download_rate"] = p.payload_down_speed;
		o["upload_rate"] = p.payload_up_speed;
		o["downloaded"] = p.total_download;
		o["uploaded"] = p.total_upload;
		o["transport"] = p.flags & lt::peer_info::utp_socket ? "utp" : "tcp";
		o["encrypted"] = bool(p.flags & (lt::peer_info::rc4_encrypted | lt::peer_info::plaintext_encrypted));
		o["incoming"] = !(p.flags & lt::peer_info::outgoing_connection);
		a.push_back(std::move(o));
	}
	return a;
}

json::array engine::trackers(std::int64_t id)
{
	json::array a;
	for (auto const& t : find(id).handle.trackers())
	{
		bool working = false, updating = false;
		std::string message;
		for (auto const& ep : t.endpoints)
			for (auto const v : {lt::protocol_version::V1, lt::protocol_version::V2})
			{
				auto const& ih = ep.info_hashes[v];
				working = working || (ih.start_sent && ih.fails == 0 && !ih.last_error);
				updating = updating || ih.updating;
				if (message.empty()) message = !ih.message.empty() ? ih.message : ih.last_error ? ih.last_error.message() : "";
			}
		json::object o;
		o["url"] = t.url;
		o["tier"] = int(t.tier);
		o["state"] = working ? "working" : updating ? "updating" : message.empty() ? "waiting" : "error";
		o["message"] = working ? "" : message;
		a.push_back(std::move(o));
	}
	return a;
}

std::int64_t engine::rss_interval()
{
	std::lock_guard const lock(m_settings_mutex);
	return m_settings.integer("rss_interval");
}

fetch_options engine::fetch_via()
{
	std::lock_guard const lock(m_settings_mutex);
	fetch_options o;
	o.cancelled = &m_fetches_cancelled;
	if (std::string const name = m_settings.text("network_interface"); !name.empty())
	{
		auto const n = find_interface(name);
		if (n.addresses.empty()) throw api_error(503, "offline", "the network adapter \"" + name + "\" is not connected");
		o.device = n.device;
		o.index_v4 = n.index_v4;
		o.index_v6 = n.index_v6;
		return o;
	}
	o.local_address = m_settings.text("listen_address");
	if (std::string const type = m_settings.text("proxy_type"); type != "none")
	{
		o.proxy = (type == "socks5" ? "socks5h://" : "http://") + m_settings.text("proxy_host") + ":" + std::to_string(m_settings.integer("proxy_port"));
		o.proxy_username = m_settings.text("proxy_username");
		o.proxy_password = m_settings.text("proxy_password");
	}
	return o;
}

json::object engine::get_settings()
{
	std::lock_guard const lock(m_settings_mutex);
	return m_settings.public_values();
}

json::object engine::patch_settings(json::object const& r, std::string const& by)
{
	std::lock_guard const lock(m_settings_mutex);
	bool const had_pex = m_settings.pex();
	settings next = m_settings;
	next.patch(r);
	if (r.contains("watch_folders"))
	{
		// A folder that was there once may be on a drive that is gone now, so only new ones are checked.
		auto const& before = m_settings.values().at("watch_folders").as_array();
		for (auto const& f : next.values().at("watch_folders").as_array())
		{
			auto const& path = f.at("path");
			std::error_code ec;
			if (std::none_of(before.begin(), before.end(), [&](json::value const& o) { return o.at("path") == path; })
				&& !std::filesystem::is_directory(std::string(path.as_string()), ec))
				throw api_error(400, "invalid_setting", "watch_folders: there is no folder " + std::string(path.as_string()));
		}
	}
	if (r.contains("ip_filter_file"))
	{
		// Also reads the same file again. Throws before anything has changed when it is unusable.
		ip_list const list = next.text("ip_filter_file").empty() ? ip_list{} : read_ip_list(next.text("ip_filter_file"));
		if (list.ignored) log("warn", "lines of the IP filter were ignored", {{"lines", list.ignored}});
		m_session->set_ip_filter(list.filter);
		std::lock_guard const inner(m_mutex);
		m_ip_rules = list.rules;
	}
	// So that one can tell later who changed what. Values that may hold a secret are left out.
	json::object changes;
	for (auto const& kv : next.values())
	{
		if (kv.value() == m_settings.values().at(kv.key())) continue;
		bool const secret = kv.key() == "proxy_password" || kv.key() == "proxy_username" || kv.key() == "webhook_url";
		changes[kv.key()] = secret ? json::value("(not shown)") : kv.value();
	}
	if (!changes.empty()) log("info", "settings changed", {{"by", by}, {"changes", std::move(changes)}});
	m_settings = std::move(next);
	std::string const saved = json::serialize(m_settings.values());
	m_db.set("settings", {saved.begin(), saved.end()});
	if (r.contains("network_interface"))
	{
		// Nothing may use another adapter from here on; the next tick opens the new one.
		std::string const name = m_settings.text("network_interface");
		m_interface = {};
		m_interface.name = name.empty() ? "?" : name; // differs from what apply_interface() will find
		if (!name.empty()) m_session->pause();
	}
	m_session->apply_settings(pack()); // apply_schedule() does the rest
	if (r.contains("limit_local_peers")) apply_peer_classes(); // counts for new connections
	if (m_settings.pex() != had_pex)
	{
		std::vector<lt::torrent_handle> handles;
		{
			std::lock_guard const inner(m_mutex);
			for (auto const& [id, e] : m_torrents) handles.push_back(e.handle);
		}
		for (auto const& h : handles)
		{
			if (had_pex) h.set_flags(lt::torrent_flags::disable_pex);
			else h.unset_flags(lt::torrent_flags::disable_pex);
		}
	}
	return m_settings.public_values();
}

#include "engine.hpp"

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
#include <filesystem>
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
std::string to_text(T const& v) { std::ostringstream s; s << v; return s.str(); }

std::string decode_base64(std::string_view in)
{
	std::string out;
	out.reserve(in.size() * 3 / 4);
	std::uint32_t bits = 0;
	int n = 0;
	while (!in.empty() && in.back() == '=') in.remove_suffix(1);
	for (char const c : in)
	{
		int const v = c >= 'A' && c <= 'Z' ? c - 'A' : c >= 'a' && c <= 'z' ? c - 'a' + 26
			: c >= '0' && c <= '9' ? c - '0' + 52 : c == '+' ? 62 : c == '/' ? 63 : -1;
		if (v < 0) throw api_error(400, "invalid_torrent", "\"torrent\" is not valid base64");
		bits = (bits << 6) | std::uint32_t(v);
		n += 6;
		if (n >= 8)
		{
			n -= 8;
			out.push_back(char((bits >> n) & 0xff));
		}
	}
	return out;
}

std::string encode_base64(std::string const& in)
{
	static char const digits[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
	std::string out;
	for (std::size_t i = 0; i < in.size(); i += 3)
	{
		std::uint32_t v = 0;
		for (std::size_t k = 0; k < 3; ++k) v = (v << 8) | (i + k < in.size() ? static_cast<unsigned char>(in[i + k]) : 0u);
		for (std::size_t k = 0; k < 4; ++k) out.push_back(i + k <= in.size() ? digits[(v >> (18 - 6 * k)) & 63] : '=');
	}
	return out;
}

std::string text(json::object const& o, char const* key)
{
	if (!o.at(key).is_string()) throw api_error(400, "invalid_request", std::string(key) + " must be a string");
	return std::string(o.at(key).get_string());
}

bool boolean(json::object const& o, char const* key)
{
	if (!o.at(key).is_bool()) throw api_error(400, "invalid_request", std::string(key) + " must be true or false");
	return o.at(key).get_bool();
}

int integer(json::value const& v, char const* key, std::int64_t low, std::int64_t high)
{
	if (!v.is_int64() || v.get_int64() < low || v.get_int64() > high)
		throw api_error(400, "invalid_request", std::string(key) + " must be an integer from "
			+ std::to_string(low) + " to " + std::to_string(high));
	return int(v.get_int64());
}

void only_keys(json::object const& o, std::initializer_list<std::string_view> allowed)
{
	for (auto const& kv : o)
		if (std::find(allowed.begin(), allowed.end(), std::string_view(kv.key())) == allowed.end())
			throw api_error(400, "invalid_request", "unknown field: " + std::string(kv.key()));
}

std::string absolute_path(json::object const& o, char const* key)
{
	std::string const p = text(o, key);
	if (!std::filesystem::path(p).is_absolute())
		throw api_error(400, "invalid_request", std::string(key) + " must be an absolute path");
	return p;
}

lt::add_torrent_params parse_source(json::object const& r)
{
	bool const magnet = r.contains("magnet");
	if (magnet == r.contains("torrent"))
		throw api_error(400, "invalid_request", "give either \"magnet\" or \"torrent\"");
	lt::error_code ec;
	lt::add_torrent_params atp = magnet ? lt::parse_magnet_uri(text(r, "magnet"), ec)
		: lt::load_torrent_buffer(decode_base64(text(r, "torrent")), ec, {});
	if (ec) throw api_error(400, magnet ? "invalid_magnet" : "invalid_torrent", ec.message());
	return atp;
}

char const* state_name(lt::torrent_status const& s)
{
	if (s.errc) return "error";
	if (s.state == lt::torrent_status::checking_resume_data || s.state == lt::torrent_status::checking_files) return "checking";
	if (s.flags & lt::torrent_flags::paused) return s.flags & lt::torrent_flags::auto_managed ? "queued" : "paused";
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
	params.settings = m_settings.pack();
	m_session = std::make_unique<lt::session>(std::move(params));
	load();
	m_thread = std::thread([this] { run(); });
}

engine::~engine() { stop(); }

void engine::load()
{
	std::map<std::int64_t, bool> dirty;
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
		dirty.emplace(row.id, row.dirty);
	}

	for (std::size_t seen = 0; seen < dirty.size();)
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
			entry e{added->handle, added->handle.status(), dirty.at(id)};
			std::lock_guard const lock(m_mutex);
			m_torrents.emplace(id, std::move(e));
		}
	}
	log("info", "torrents loaded", {{"count", dirty.size()}, {"rechecking", rechecking}});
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
		for (auto const& [id, e] : m_torrents)
		{
			handles.push_back(e.handle);
			if (e.status.has_metadata && !e.status.is_finished) unfinished.push_back(e.handle);
		}
	}
	auto const deadline = clk::now() + 30s;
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
	else if (lt::alert_cast<lt::cache_flushed_alert>(a)) --m_outstanding_flush; // answers flush_cache() in stop()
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
	else if (auto const* m = lt::alert_cast<lt::metadata_received_alert>(a)) request_resume(m->handle);
	else if (auto const* t = lt::alert_cast<lt::torrent_finished_alert>(a)) request_resume(t->handle);
	else if (auto const* p = lt::alert_cast<lt::torrent_paused_alert>(a)) request_resume(p->handle);
	else if (auto const* s = lt::alert_cast<lt::storage_moved_alert>(a)) request_resume(s->handle);
	else if (auto const* st = lt::alert_cast<lt::session_stats_alert>(a))
	{
		static int const recv = lt::find_metric_idx("net.recv_payload_bytes");
		static int const sent = lt::find_metric_idx("net.sent_payload_bytes");
		static int const nodes = lt::find_metric_idx("dht.dht_nodes");
		auto const c = st->counters();
		double const dt = std::chrono::duration<double>(st->timestamp() - m_last_stats).count();
		{
			std::lock_guard const lock(m_mutex);
			if (m_last_stats != lt::time_point{} && dt > 0)
			{
				m_down_rate = std::int64_t(double(c[recv] - m_last_recv) / dt);
				m_up_rate = std::int64_t(double(c[sent] - m_last_sent) / dt);
			}
			m_dht_nodes = c[nodes];
		}
		m_last_recv = c[recv];
		m_last_sent = c[sent];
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
	}
}

void engine::tick()
{
	publish();
	m_session->post_torrent_updates();
	m_session->post_session_stats();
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
		std::string const message = json::serialize(json::object{{"type", "update"}, {"status", status_locked()},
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
	l(json::serialize(json::object{{"type", "snapshot"}, {"status", status_locked()}, {"torrents", std::move(torrents)}}));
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
	o["name"] = s.name;
	o["state"] = state_name(s);
	o["error"] = s.errc ? json::value(s.errc.message()) : none;
	o["info_hash_v1"] = s.info_hashes.has_v1() ? json::value(to_text(s.info_hashes.v1)) : none;
	o["info_hash_v2"] = s.info_hashes.has_v2() ? json::value(to_text(s.info_hashes.v2)) : none;
	o["save_path"] = s.save_path;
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
	o["added_at"] = std::int64_t(s.added_time);
	o["completed_at"] = s.completed_time > 0 ? json::value(std::int64_t(s.completed_time)) : none;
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

json::object engine::inspect(json::object const& r)
{
	only_keys(r, {"magnet", "torrent"});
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

json::object engine::add(json::object const& r)
{
	only_keys(r, {"magnet", "torrent", "save_path", "paused", "sequential", "file_priorities"});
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

	// The row comes first: a torrent that runs but is not stored would be lost at the next start.
	std::int64_t const id = m_db.insert_torrent(lt::write_resume_data_buf(atp));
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
		entry e{h, h.status(), false};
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
	m_db.remove_torrent(id);
	m_session->remove_torrent(h, delete_files ? lt::session::delete_files : lt::remove_flags_t{});
	log("info", "torrent removed", {{"id", id}, {"delete_files", delete_files}});
}

json::object engine::patch(std::int64_t id, json::object const& r)
{
	only_keys(r, {"paused", "sequential", "download_limit", "upload_limit", "queue", "save_path"});
	auto const h = find(id).handle;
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

json::array engine::peers(std::int64_t id)
{
	std::vector<lt::peer_info> peers;
	find(id).handle.get_peer_info(peers);
	json::array a;
	for (auto const& p : peers)
	{
		json::object o;
		o["address"] = to_text(p.remote_endpoint());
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

json::object engine::get_settings()
{
	std::lock_guard const lock(m_settings_mutex);
	return m_settings.public_values();
}

json::object engine::patch_settings(json::object const& r)
{
	std::lock_guard const lock(m_settings_mutex);
	bool const had_pex = m_settings.pex();
	m_settings.patch(r);
	std::string const saved = json::serialize(m_settings.values());
	m_db.set("settings", {saved.begin(), saved.end()});
	m_session->apply_settings(m_settings.pack());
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

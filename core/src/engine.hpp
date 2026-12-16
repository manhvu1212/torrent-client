#pragma once

#include "settings.hpp"
#include "store.hpp"

#include <libtorrent/alert.hpp>
#include <libtorrent/session.hpp>
#include <libtorrent/torrent_handle.hpp>
#include <libtorrent/torrent_status.hpp>

#include <atomic>
#include <chrono>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <thread>

// Owns the libtorrent session and the list of torrents. All public functions are thread-safe and speak JSON.
// Torrents are known by the id of their database row: an info-hash can change when magnet metadata arrives.
class engine
{
public:
	using listener = std::function<void(std::string const&)>;

	// `overrides` are settings that replace the saved ones at this start.
	engine(store& db, std::string const& default_download_dir, json::object const& overrides);
	~engine();

	// Saves all state and closes the session. Nothing else may be called afterwards.
	void stop();

	json::object status();
	json::array list();
	json::object get(std::int64_t id);
	// What a torrent file or magnet link holds, without adding it.
	json::object inspect(json::object const& request);
	json::object add(json::object const& request);
	void remove(std::int64_t id, bool delete_files);
	json::object patch(std::int64_t id, json::object const& request);
	void recheck(std::int64_t id);
	void reannounce(std::int64_t id);
	json::array files(std::int64_t id);
	void patch_files(std::int64_t id, json::object const& request);
	json::object pieces(std::int64_t id);
	json::array peers(std::int64_t id);
	json::array trackers(std::int64_t id);
	json::object get_settings();
	json::object patch_settings(json::object const& request);

	// The listener first gets a snapshot, then one update per second with what changed. It must not block.
	int subscribe(listener l);
	void unsubscribe(int token);

private:
	struct entry
	{
		lt::torrent_handle handle;
		lt::torrent_status status;
		bool dirty = false; // same meaning as store::torrent_row::dirty
	};

	void load();
	void run();
	void handle(lt::alert* a);
	void tick();
	void publish();
	void request_resume(lt::torrent_handle const& h);
	void drain(int& counter, std::chrono::steady_clock::time_point deadline);
	entry find(std::int64_t id);
	json::object to_json(std::int64_t id, entry const& e) const;
	json::object status_locked() const;

	store& m_db;
	std::mutex m_settings_mutex;
	settings m_settings;
	std::unique_ptr<lt::session> m_session;

	// Guards the block below. Never held while waiting for libtorrent.
	std::mutex m_mutex;
	std::map<std::int64_t, entry> m_torrents;
	std::set<std::int64_t> m_changed, m_removed;
	std::map<int, listener> m_listeners;
	int m_next_listener = 0;
	std::int64_t m_down_rate = 0, m_up_rate = 0, m_dht_nodes = 0;
	int m_listen_port = 0;

	// Only used by the alert thread, and by stop() after that thread has ended.
	int m_outstanding_resume = 0, m_outstanding_flush = 0;
	std::int64_t m_last_recv = 0, m_last_sent = 0;
	lt::time_point m_last_stats{};
	std::chrono::steady_clock::time_point m_next_tick{}, m_next_save{};

	std::atomic<bool> m_stop{false};
	bool m_stopped = false;
	std::thread m_thread;
};

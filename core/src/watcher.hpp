#pragma once

#include "engine.hpp"
#include "store.hpp"

#include <condition_variable>
#include <filesystem>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <thread>

// Adds the torrent files that appear in the folders of the setting watch_folders. The files stay as they are; which ones
// are done is remembered in the database. A file counts as new when its path, size or time has changed.
class watcher
{
public:
	watcher(store& db, engine& core);
	~watcher();

private:
	using stamp = std::pair<std::int64_t, std::int64_t>; // size and time of the last change

	void run();
	void scan();
	// Returns false when a folder cannot be read, for example because a network drive is gone.
	bool visit(json::object const& folder, std::filesystem::path const& below, std::filesystem::path const& target);
	void take(json::object const& folder, std::filesystem::path const& file, std::filesystem::path const& below, std::string const& target);
	bool stopping();

	store& m_db;
	engine& m_core;
	std::mutex m_mutex;
	std::condition_variable m_wake;
	bool m_stop = false;

	// Only used by the thread.
	std::map<std::string, stamp> m_known;
	std::map<std::string, int> m_attempts; // files that could not be added so far
	std::set<std::string> m_present, m_visited; // in this scan

	std::thread m_thread;
};

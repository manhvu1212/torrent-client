#pragma once

#include <cstdint>
#include <filesystem>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

struct sqlite3;

// Everything that must survive a restart. Thread-safe; every call is one transaction.
class store
{
public:
	struct torrent_row
	{
		std::int64_t id;
		std::vector<char> resume;
		// Data was written since the last clean stop, so the resume data may not match the disk.
		bool dirty;
		std::string label;
		bool exempt; // keeps seeding although a seed limit is reached, because the user resumed it
		std::int64_t ratio_limit, time_limit; // see engine::entry
	};
	struct feed_row
	{
		std::int64_t id;
		std::string url, title;
		std::int64_t checked_at;
		std::string error;
	};
	struct file_row
	{
		std::string path;
		std::int64_t size, changed;
	};
	// 0 = new, below 0 = that many failed attempts
	static constexpr int item_added = 1;
	struct item_row
	{
		std::int64_t id, feed;
		std::string guid, title, url;
		std::int64_t published;
		int state;
		std::string error;
	};

	explicit store(std::filesystem::path const& file);
	~store();
	store(store const&) = delete;
	store& operator=(store const&) = delete;

	std::vector<torrent_row> torrents();
	std::int64_t insert_torrent(std::vector<char> const& resume, std::string const& label);
	// These do nothing when the torrent has been removed in the meantime.
	void update_resume(std::int64_t id, std::vector<char> const& resume);
	void set_dirty(std::int64_t id, bool dirty);
	void clear_all_dirty();
	void set_label(std::int64_t id, std::string const& label);
	void set_exempt(std::int64_t id, bool exempt);
	void set_seed_limits(std::int64_t id, std::int64_t ratio, std::int64_t time); // also ends the exemption
	void remove_torrent(std::int64_t id);

	std::vector<feed_row> feeds();
	std::int64_t insert_feed(std::string const& url); // 0 when it exists
	bool set_feed_url(std::int64_t id, std::string const& url);
	void set_feed_checked(std::int64_t id, std::string const& title, std::int64_t at, std::string const& error);
	bool remove_feed(std::int64_t id);
	void insert_feed_item(std::int64_t feed, item_row const& item); // does nothing when it is known
	void trim_feed(std::int64_t feed, int keep);
	std::vector<item_row> feed_items(std::optional<std::int64_t> feed); // newest first
	void set_item_state(std::int64_t id, int state, std::string const& error);
	bool has_episode(std::string const& rule, std::string const& episode);
	void add_episode(std::string const& rule, std::string const& episode);

	// The files of watched folders that have been dealt with.
	std::vector<file_row> watched_files();
	void set_watched_file(file_row const& f);
	void forget_watched_file(std::string const& path);

	std::optional<std::vector<char>> get(std::string const& key);
	void set(std::string const& key, std::vector<char> const& value);

private:
	struct statement;
	void exec(char const* sql);

	sqlite3* m_db = nullptr;
	std::mutex m_mutex;
};

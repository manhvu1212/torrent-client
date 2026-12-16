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
	};

	explicit store(std::filesystem::path const& file);
	~store();
	store(store const&) = delete;
	store& operator=(store const&) = delete;

	std::vector<torrent_row> torrents();
	std::int64_t insert_torrent(std::vector<char> const& resume);
	// These do nothing when the torrent has been removed in the meantime.
	void update_resume(std::int64_t id, std::vector<char> const& resume);
	void set_dirty(std::int64_t id, bool dirty);
	void clear_all_dirty();
	void remove_torrent(std::int64_t id);

	std::optional<std::vector<char>> get(std::string const& key);
	void set(std::string const& key, std::vector<char> const& value);

private:
	struct statement;
	void exec(char const* sql);

	sqlite3* m_db = nullptr;
	std::mutex m_mutex;
};

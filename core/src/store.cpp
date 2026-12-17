#include "store.hpp"

#include <fstream>
#include <sqlite3.h>
#include <stdexcept>

namespace {
[[noreturn]] void fail(sqlite3* db, std::string const& what)
{
	throw std::runtime_error("database: " + what + ": " + sqlite3_errmsg(db));
}
}

struct store::statement
{
	statement(sqlite3* db_, char const* sql) : db(db_)
	{
		if (sqlite3_prepare_v2(db, sql, -1, &st, nullptr) != SQLITE_OK) fail(db, sql);
	}
	~statement() { sqlite3_finalize(st); }
	statement(statement const&) = delete;
	statement& operator=(statement const&) = delete;

	statement& bind(std::int64_t v) { check(sqlite3_bind_int64(st, ++n, v)); return *this; }
	statement& bind(std::string const& v)
	{ check(sqlite3_bind_text64(st, ++n, v.data(), v.size(), SQLITE_TRANSIENT, SQLITE_UTF8)); return *this; }
	statement& bind(std::vector<char> const& v)
	{ check(sqlite3_bind_blob64(st, ++n, v.empty() ? "" : v.data(), v.size(), SQLITE_TRANSIENT)); return *this; }

	bool step()
	{
		int const r = sqlite3_step(st);
		if (r != SQLITE_ROW && r != SQLITE_DONE) fail(db, "step");
		return r == SQLITE_ROW;
	}
	std::vector<char> blob(int col)
	{
		auto const* p = static_cast<char const*>(sqlite3_column_blob(st, col));
		return p ? std::vector<char>(p, p + sqlite3_column_bytes(st, col)) : std::vector<char>{};
	}
	std::string string(int col)
	{
		auto const* p = reinterpret_cast<char const*>(sqlite3_column_text(st, col));
		return p ? std::string(p, std::size_t(sqlite3_column_bytes(st, col))) : std::string{};
	}
	std::int64_t integer(int col) { return sqlite3_column_int64(st, col); }

	void check(int r) { if (r != SQLITE_OK) fail(db, "bind"); }
	sqlite3* db;
	sqlite3_stmt* st = nullptr;
	int n = 0;
};

store::store(std::filesystem::path const& file)
{
	// The database holds the API token and the proxy password. SQLite gives its side files the same permissions.
	if (!std::filesystem::exists(file)) std::ofstream{file};
	std::filesystem::permissions(file, std::filesystem::perms::owner_read | std::filesystem::perms::owner_write);

	std::u8string const name = file.u8string();
	if (sqlite3_open(reinterpret_cast<char const*>(name.c_str()), &m_db) != SQLITE_OK)
	{
		std::string const why = sqlite3_errmsg(m_db);
		sqlite3_close(m_db);
		throw std::runtime_error("cannot open database: " + why);
	}
	try
	{
		// The lock is held until exit, so a second core on the same data directory fails here.
		exec("PRAGMA locking_mode=EXCLUSIVE");
		exec("PRAGMA journal_mode=WAL");
		exec("PRAGMA synchronous=NORMAL");
		exec("PRAGMA foreign_keys=ON");
		exec("BEGIN EXCLUSIVE");
		exec("CREATE TABLE IF NOT EXISTS torrents ("
			"id INTEGER PRIMARY KEY AUTOINCREMENT, resume BLOB NOT NULL, dirty INTEGER NOT NULL DEFAULT 0)");
		exec("CREATE TABLE IF NOT EXISTS kv (key TEXT PRIMARY KEY, value BLOB NOT NULL)");
		std::int64_t version = 0;
		{
			statement s(m_db, "PRAGMA user_version");
			s.step();
			version = s.integer(0);
		}
		if (version > 4) throw std::runtime_error("the database was written by a newer version");
		if (version < 2)
		{
			exec("ALTER TABLE torrents ADD COLUMN label TEXT NOT NULL DEFAULT ''");
			exec("ALTER TABLE torrents ADD COLUMN exempt INTEGER NOT NULL DEFAULT 0");
			exec("CREATE TABLE feeds (id INTEGER PRIMARY KEY AUTOINCREMENT, url TEXT NOT NULL UNIQUE, title TEXT NOT NULL DEFAULT '', "
				"checked_at INTEGER NOT NULL DEFAULT 0, error TEXT NOT NULL DEFAULT '')");
			exec("CREATE TABLE feed_items (id INTEGER PRIMARY KEY AUTOINCREMENT, feed INTEGER NOT NULL REFERENCES feeds(id) ON DELETE CASCADE, "
				"guid TEXT NOT NULL, title TEXT NOT NULL, url TEXT NOT NULL, published INTEGER NOT NULL, state INTEGER NOT NULL DEFAULT 0, "
				"error TEXT NOT NULL DEFAULT '', UNIQUE (feed, guid))");
			exec("CREATE TABLE rule_episodes (rule TEXT NOT NULL, episode TEXT NOT NULL, PRIMARY KEY (rule, episode))");
		}
		if (version < 3)
		{
			exec("ALTER TABLE torrents ADD COLUMN ratio_limit INTEGER NOT NULL DEFAULT -2");
			exec("ALTER TABLE torrents ADD COLUMN time_limit INTEGER NOT NULL DEFAULT -2");
		}
		if (version < 4)
		{
			exec("CREATE TABLE watched_files (path TEXT PRIMARY KEY, size INTEGER NOT NULL, changed INTEGER NOT NULL)");
			exec("PRAGMA user_version=4");
		}
		exec("COMMIT");
	}
	catch (...)
	{
		sqlite3_close_v2(m_db);
		throw;
	}
}

store::~store() { sqlite3_close(m_db); }

void store::exec(char const* sql)
{
	if (sqlite3_exec(m_db, sql, nullptr, nullptr, nullptr) != SQLITE_OK) fail(m_db, sql);
}

std::vector<store::torrent_row> store::torrents()
{
	std::lock_guard const lock(m_mutex);
	statement s(m_db, "SELECT id, resume, dirty, label, exempt, ratio_limit, time_limit FROM torrents ORDER BY id");
	std::vector<torrent_row> rows;
	while (s.step()) rows.push_back({s.integer(0), s.blob(1), s.integer(2) != 0, s.string(3), s.integer(4) != 0, s.integer(5), s.integer(6)});
	return rows;
}

std::int64_t store::insert_torrent(std::vector<char> const& resume, std::string const& label)
{
	std::lock_guard const lock(m_mutex);
	statement(m_db, "INSERT INTO torrents (resume, label) VALUES (?, ?)").bind(resume).bind(label).step();
	return sqlite3_last_insert_rowid(m_db);
}

void store::update_resume(std::int64_t id, std::vector<char> const& resume)
{
	std::lock_guard const lock(m_mutex);
	statement(m_db, "UPDATE torrents SET resume = ? WHERE id = ?").bind(resume).bind(id).step();
}

void store::set_dirty(std::int64_t id, bool dirty)
{
	std::lock_guard const lock(m_mutex);
	statement(m_db, "UPDATE torrents SET dirty = ? WHERE id = ?").bind(std::int64_t(dirty)).bind(id).step();
}

void store::set_label(std::int64_t id, std::string const& label)
{
	std::lock_guard const lock(m_mutex);
	statement(m_db, "UPDATE torrents SET label = ? WHERE id = ?").bind(label).bind(id).step();
}

void store::set_exempt(std::int64_t id, bool exempt)
{
	std::lock_guard const lock(m_mutex);
	statement(m_db, "UPDATE torrents SET exempt = ? WHERE id = ?").bind(std::int64_t(exempt)).bind(id).step();
}

void store::set_seed_limits(std::int64_t id, std::int64_t ratio, std::int64_t time)
{
	std::lock_guard const lock(m_mutex);
	statement(m_db, "UPDATE torrents SET ratio_limit = ?, time_limit = ?, exempt = 0 WHERE id = ?").bind(ratio).bind(time).bind(id).step();
}

std::vector<store::feed_row> store::feeds()
{
	std::lock_guard const lock(m_mutex);
	statement s(m_db, "SELECT id, url, title, checked_at, error FROM feeds ORDER BY id");
	std::vector<feed_row> rows;
	while (s.step()) rows.push_back({s.integer(0), s.string(1), s.string(2), s.integer(3), s.string(4)});
	return rows;
}

std::int64_t store::insert_feed(std::string const& url)
{
	std::lock_guard const lock(m_mutex);
	statement(m_db, "INSERT OR IGNORE INTO feeds (url) VALUES (?)").bind(url).step();
	return sqlite3_changes(m_db) ? sqlite3_last_insert_rowid(m_db) : 0;
}

bool store::set_feed_url(std::int64_t id, std::string const& url)
{
	std::lock_guard const lock(m_mutex);
	statement(m_db, "UPDATE OR IGNORE feeds SET url = ? WHERE id = ?").bind(url).bind(id).step();
	return sqlite3_changes(m_db) > 0;
}

void store::set_feed_checked(std::int64_t id, std::string const& title, std::int64_t at, std::string const& error)
{
	std::lock_guard const lock(m_mutex);
	statement(m_db, "UPDATE feeds SET title = ?, checked_at = ?, error = ? WHERE id = ?").bind(title).bind(at).bind(error).bind(id).step();
}

bool store::remove_feed(std::int64_t id)
{
	std::lock_guard const lock(m_mutex);
	statement(m_db, "DELETE FROM feeds WHERE id = ?").bind(id).step();
	return sqlite3_changes(m_db) > 0;
}

void store::insert_feed_item(std::int64_t feed, item_row const& i)
{
	std::lock_guard const lock(m_mutex);
	// The feed may have been removed while it was being read.
	statement(m_db, "INSERT OR IGNORE INTO feed_items (feed, guid, title, url, published) SELECT id, ?, ?, ?, ? FROM feeds WHERE id = ?")
		.bind(i.guid).bind(i.title).bind(i.url).bind(i.published).bind(feed).step();
}

void store::trim_feed(std::int64_t feed, int keep)
{
	std::lock_guard const lock(m_mutex);
	statement(m_db, "DELETE FROM feed_items WHERE feed = ? AND id NOT IN (SELECT id FROM feed_items WHERE feed = ? ORDER BY id DESC LIMIT ?)")
		.bind(feed).bind(feed).bind(std::int64_t(keep)).step();
}

std::vector<store::item_row> store::feed_items(std::optional<std::int64_t> feed)
{
	std::lock_guard const lock(m_mutex);
	statement s(m_db, feed ? "SELECT id, feed, guid, title, url, published, state, error FROM feed_items WHERE feed = ? ORDER BY published DESC, id DESC"
		: "SELECT id, feed, guid, title, url, published, state, error FROM feed_items ORDER BY published DESC, id DESC");
	if (feed) s.bind(*feed);
	std::vector<item_row> rows;
	while (s.step())
		rows.push_back({s.integer(0), s.integer(1), s.string(2), s.string(3), s.string(4), s.integer(5), int(s.integer(6)), s.string(7)});
	return rows;
}

void store::set_item_state(std::int64_t id, int state, std::string const& error)
{
	std::lock_guard const lock(m_mutex);
	statement(m_db, "UPDATE feed_items SET state = ?, error = ? WHERE id = ?").bind(std::int64_t(state)).bind(error).bind(id).step();
}

bool store::has_episode(std::string const& rule, std::string const& episode)
{
	std::lock_guard const lock(m_mutex);
	statement s(m_db, "SELECT 1 FROM rule_episodes WHERE rule = ? AND episode = ?");
	return s.bind(rule).bind(episode).step();
}

void store::add_episode(std::string const& rule, std::string const& episode)
{
	std::lock_guard const lock(m_mutex);
	statement(m_db, "INSERT OR IGNORE INTO rule_episodes (rule, episode) VALUES (?, ?)").bind(rule).bind(episode).step();
}

void store::clear_all_dirty()
{
	std::lock_guard const lock(m_mutex);
	exec("UPDATE torrents SET dirty = 0 WHERE dirty != 0");
}

void store::remove_torrent(std::int64_t id)
{
	std::lock_guard const lock(m_mutex);
	statement(m_db, "DELETE FROM torrents WHERE id = ?").bind(id).step();
}

std::vector<store::file_row> store::watched_files()
{
	std::lock_guard const lock(m_mutex);
	statement s(m_db, "SELECT path, size, changed FROM watched_files");
	std::vector<file_row> rows;
	while (s.step()) rows.push_back({s.string(0), s.integer(1), s.integer(2)});
	return rows;
}

void store::set_watched_file(file_row const& f)
{
	std::lock_guard const lock(m_mutex);
	statement(m_db, "INSERT OR REPLACE INTO watched_files (path, size, changed) VALUES (?, ?, ?)").bind(f.path).bind(f.size).bind(f.changed).step();
}

void store::forget_watched_file(std::string const& path)
{
	std::lock_guard const lock(m_mutex);
	statement(m_db, "DELETE FROM watched_files WHERE path = ?").bind(path).step();
}

std::optional<std::vector<char>> store::get(std::string const& key)
{
	std::lock_guard const lock(m_mutex);
	statement s(m_db, "SELECT value FROM kv WHERE key = ?");
	s.bind(key);
	if (!s.step()) return std::nullopt;
	return s.blob(0);
}

void store::set(std::string const& key, std::vector<char> const& value)
{
	std::lock_guard const lock(m_mutex);
	statement(m_db, "INSERT INTO kv (key, value) VALUES (?, ?) ON CONFLICT(key) DO UPDATE SET value = excluded.value")
		.bind(key).bind(value).step();
}

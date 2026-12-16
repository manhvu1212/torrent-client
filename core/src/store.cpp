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
		exec("BEGIN EXCLUSIVE");
		exec("CREATE TABLE IF NOT EXISTS torrents ("
			"id INTEGER PRIMARY KEY AUTOINCREMENT, resume BLOB NOT NULL, dirty INTEGER NOT NULL DEFAULT 0)");
		exec("CREATE TABLE IF NOT EXISTS kv (key TEXT PRIMARY KEY, value BLOB NOT NULL)");
		{
			statement version(m_db, "PRAGMA user_version");
			version.step();
			if (version.integer(0) > 1) throw std::runtime_error("the database was written by a newer version");
		}
		exec("PRAGMA user_version=1");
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
	statement s(m_db, "SELECT id, resume, dirty FROM torrents ORDER BY id");
	std::vector<torrent_row> rows;
	while (s.step()) rows.push_back({s.integer(0), s.blob(1), s.integer(2) != 0});
	return rows;
}

std::int64_t store::insert_torrent(std::vector<char> const& resume)
{
	std::lock_guard const lock(m_mutex);
	statement(m_db, "INSERT INTO torrents (resume) VALUES (?)").bind(resume).step();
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

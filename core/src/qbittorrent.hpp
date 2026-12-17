#pragma once

#include "engine.hpp"
#include "store.hpp"

#include <chrono>
#include <map>
#include <mutex>
#include <string>
#include <string_view>

// The part of the qBittorrent WebUI API (/api/v2) that Sonarr, Radarr and similar programs use. The user name can be
// anything; the password is the access token.
class qbittorrent
{
public:
	struct question
	{
		bool post = false;
		std::string_view path; // without /api/v2/
		std::string_view query, content_type, body, cookie;
		bool has_token = false; // the Authorization header was right
	};
	struct answer
	{
		int status = 200;
		std::string body, type = "text/plain; charset=utf-8", cookie;
	};

	qbittorrent(engine& core, store& db, std::string token) : m_core(core), m_db(db), m_token(std::move(token)) {}

	answer handle(question const& q);

private:
	using form = std::multimap<std::string, std::string>;

	answer log_in(form const& f);
	bool logged_in(std::string_view cookie);
	answer change(std::string_view action, form const& f);
	answer add(form const& f);
	json::array info(form const& f);
	json::object properties(std::int64_t id);
	json::array trackers(std::int64_t id);
	json::array files(std::int64_t id);
	json::object preferences();
	json::object main_data();
	json::object categories();
	json::object saved_categories();
	void save_category(std::string const& name, std::string const* path); // no path = remove
	std::vector<std::int64_t> chosen(form const& f, char const* key);
	std::int64_t one(form const& f);

	engine& m_core;
	store& m_db;
	std::string const m_token;
	std::mutex m_mutex;
	std::map<std::string, std::chrono::steady_clock::time_point> m_sessions; // id -> last use
};

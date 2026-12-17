#pragma once

#include "engine.hpp"
#include "store.hpp"

#include <condition_variable>
#include <mutex>
#include <set>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

struct feed_entry
{
	std::string guid, title, url;
	std::int64_t published = 0; // 0 = the feed does not say
};
struct parsed_feed
{
	std::string title;
	std::vector<feed_entry> items;
};

// RSS 2.0 and Atom. Throws api_error when it is neither.
parsed_feed parse_feed(std::string const& xml);

// A filter is a list of words: all must occur, "a|b" is either, "-a" must not occur; * and ? are wildcards.
// Upper and lower case are the same for ASCII letters.
bool filter_matches(std::string_view filter, std::string_view title);

// "s02e05" for "Show.S02E05.1080p" or "Show 2x05", "2026-12-16" for a daily show, empty when there is none.
std::string episode_of(std::string_view title);

// Reads the feeds in the background and adds what the rules select.
class rss
{
public:
	rss(store& db, engine& core);
	~rss();

	json::array feeds();
	json::object add_feed(json::object const& request);
	json::object patch_feed(std::int64_t id, json::object const& request);
	void remove_feed(std::int64_t id);
	void refresh(std::int64_t id);
	json::array items(std::int64_t id);
	json::array rules();
	json::array set_rules(json::value const& request);
	// The titles of all known items that a filter selects.
	json::array test(json::object const& request);

private:
	void run();
	void update(store::feed_row const& feed);
	void apply_rules();
	json::object to_json(store::feed_row const& f);

	store& m_db;
	engine& m_core;
	std::mutex m_mutex;
	std::condition_variable m_wake;
	bool m_stop = false, m_rules_changed = true;
	std::set<std::int64_t> m_due; // refresh asked for
	std::set<std::int64_t> m_busy;
	json::array m_rules;
	std::thread m_thread;
};

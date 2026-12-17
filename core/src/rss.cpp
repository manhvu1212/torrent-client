#include "rss.hpp"
#include "fetch.hpp"

#include <curl/curl.h> // curl_getdate
#include <pugixml.hpp>

#include <algorithm>
#include <chrono>
#include <cstring>
#include <ctime>
#include <regex>

using namespace std::chrono_literals;

namespace {

std::string lower(std::string_view s)
{
	std::string r(s);
	std::transform(r.begin(), r.end(), r.begin(), [](unsigned char c) { return c < 128 ? char(std::tolower(c)) : char(c); });
	return r;
}

// Does `pattern` occur anywhere in `text`? Both are lower case already.
bool contains(std::string_view text, std::string_view pattern)
{
	if (pattern.find_first_of("*?") == pattern.npos) return text.find(pattern) != text.npos;
	// Wildcard match of "*pattern*", without recursion.
	std::string const p = "*" + std::string(pattern) + "*";
	std::size_t t = 0, i = 0, star = p.npos, mark = 0;
	while (t < text.size())
	{
		if (i < p.size() && p[i] == '*') { star = i++; mark = t; }
		else if (i < p.size() && (p[i] == '?' || p[i] == text[t])) { ++i; ++t; }
		else if (star != p.npos) { i = star + 1; t = ++mark; }
		else return false;
	}
	while (i < p.size() && p[i] == '*') ++i;
	return i == p.size();
}

bool any_of(std::string_view text, std::string_view alternatives)
{
	while (true)
	{
		auto const bar = alternatives.find('|');
		auto const one = alternatives.substr(0, bar);
		if (!one.empty() && contains(text, one)) return true;
		if (bar == alternatives.npos) return false;
		alternatives.remove_prefix(bar + 1);
	}
}

std::int64_t parse_date(char const* s)
{
	if (!*s) return 0;
	std::tm tm{};
	int offset_hours = 0, offset_minutes = 0;
	char sign = 'Z';
	// Atom dates, for example 2026-12-16T09:30:00Z or ...+07:00
	int length = 0;
	if (std::sscanf(s, "%4d-%2d-%2dT%2d:%2d:%2d%n", &tm.tm_year, &tm.tm_mon, &tm.tm_mday, &tm.tm_hour, &tm.tm_min, &tm.tm_sec, &length) == 6)
	{
		char const* zone = s + length;
		while (*zone == '.' || (*zone >= '0' && *zone <= '9')) ++zone;
		if (std::sscanf(zone, "%c%2d:%2d", &sign, &offset_hours, &offset_minutes) != 3) offset_hours = offset_minutes = 0;
		char http[64];
		static char const* const months[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
		if (tm.tm_mon < 1 || tm.tm_mon > 12) return 0;
		std::snprintf(http, sizeof(http), "%d %s %d %02d:%02d:%02d GMT", tm.tm_mday, months[tm.tm_mon - 1], tm.tm_year, tm.tm_hour, tm.tm_min, tm.tm_sec);
		std::time_t const t = curl_getdate(http, nullptr);
		std::int64_t const offset = (offset_hours * 60 + offset_minutes) * 60;
		return t < 0 ? 0 : std::int64_t(t) - (sign == '-' ? -offset : offset);
	}
	std::time_t const t = curl_getdate(s, nullptr);
	return t < 0 ? 0 : std::int64_t(t);
}

bool is_torrent_link(std::string const& url)
{
	std::string const u = lower(url);
	return u.rfind("magnet:", 0) == 0 || u.find(".torrent") != u.npos;
}

std::string trimmed(char const* s)
{
	std::string_view v(s);
	auto const from = v.find_first_not_of(" \t\r\n");
	return from == v.npos ? "" : std::string(v.substr(from, v.find_last_not_of(" \t\r\n") - from + 1));
}

} // namespace

parsed_feed parse_feed(std::string const& xml)
{
	pugi::xml_document doc;
	if (auto const r = doc.load_buffer(xml.data(), xml.size()); !r)
		throw api_error(502, "invalid_feed", std::string("not a valid feed: ") + r.description());

	parsed_feed feed;
	if (auto const channel = doc.child("rss").child("channel"))
	{
		feed.title = trimmed(channel.child_value("title"));
		for (auto const item : channel.children("item"))
		{
			feed_entry e;
			e.title = trimmed(item.child_value("title"));
			std::string const link = trimmed(item.child_value("link"));
			// The enclosure is the torrent; the link is often only the page about it.
			for (auto const x : item.children("enclosure"))
			{
				std::string const url = x.attribute("url").value();
				if (e.url.empty() || std::strcmp(x.attribute("type").value(), "application/x-bittorrent") == 0) e.url = url;
			}
			for (auto const x : item.children("torznab:attr"))
				if (std::strcmp(x.attribute("name").value(), "magneturl") == 0 && e.url.empty()) e.url = x.attribute("value").value();
			if (e.url.empty() || (!is_torrent_link(e.url) && is_torrent_link(link))) e.url = link;
			e.guid = trimmed(item.child_value("guid"));
			e.published = parse_date(item.child_value("pubDate"));
			feed.items.push_back(std::move(e));
		}
	}
	else if (auto const atom = doc.child("feed"))
	{
		feed.title = trimmed(atom.child_value("title"));
		for (auto const item : atom.children("entry"))
		{
			feed_entry e;
			e.title = trimmed(item.child_value("title"));
			for (auto const x : item.children("link"))
			{
				std::string const url = x.attribute("href").value();
				if (e.url.empty() || is_torrent_link(url) || std::strcmp(x.attribute("rel").value(), "enclosure") == 0) e.url = url;
			}
			e.guid = trimmed(item.child_value("id"));
			e.published = parse_date(*item.child_value("published") ? item.child_value("published") : item.child_value("updated"));
			feed.items.push_back(std::move(e));
		}
	}
	else throw api_error(502, "invalid_feed", "this address is neither an RSS nor an Atom feed");

	std::erase_if(feed.items, [](feed_entry const& e) { return e.url.empty() || e.title.empty(); });
	for (auto& e : feed.items)
		if (e.guid.empty()) e.guid = e.url;
	return feed;
}

bool filter_matches(std::string_view filter, std::string_view title)
{
	std::string const f = lower(filter), t = lower(title);
	std::string_view rest = f;
	bool any = false;
	while (true)
	{
		auto const from = rest.find_first_not_of(" \t");
		if (from == rest.npos) return any; // an empty filter selects nothing
		rest.remove_prefix(from);
		auto const end = std::min(rest.find_first_of(" \t"), rest.size());
		std::string_view word = rest.substr(0, end);
		rest.remove_prefix(end);
		bool const negative = word.size() > 1 && word[0] == '-';
		if (negative) word.remove_prefix(1);
		if (any_of(t, word) == negative) return false;
		any = true;
	}
}

std::string episode_of(std::string_view title)
{
	static std::regex const season("(?:^|[^a-z0-9])s(\\d{1,2})[ ._-]?e(\\d{1,3})(?![0-9])"), cross("(?:^|[^a-z0-9])(\\d{1,2})x(\\d{2,3})(?![0-9])"),
		day("(?:^|[^0-9])((?:19|20)\\d\\d)[ ._-](\\d\\d)[ ._-](\\d\\d)(?![0-9])");
	std::string const t = lower(title);
	std::smatch m;
	if (std::regex_search(t, m, season) || std::regex_search(t, m, cross))
	{
		char text[24];
		std::snprintf(text, sizeof(text), "s%02de%02d", std::stoi(m[1]), std::stoi(m[2]));
		return text;
	}
	if (std::regex_search(t, m, day)) return m[1].str() + "-" + m[2].str() + "-" + m[3].str();
	return "";
}

rss::rss(store& db, engine& core) : m_db(db), m_core(core)
{
	if (auto const saved = db.get("rss_rules"))
		m_rules = json::parse(std::string_view(saved->data(), saved->size())).as_array();
	m_thread = std::thread([this] { run(); });
}

rss::~rss()
{
	{
		std::lock_guard const lock(m_mutex);
		m_stop = true;
	}
	m_wake.notify_all();
	m_thread.join();
}

void rss::run()
{
	std::unique_lock lock(m_mutex);
	while (!m_stop)
	{
		bool const rules_changed = std::exchange(m_rules_changed, false);
		std::set<std::int64_t> const asked = std::exchange(m_due, {});
		lock.unlock();
		bool news = rules_changed;
		try
		{
			std::int64_t const interval = m_core.rss_interval() * 60, now = std::time(nullptr);
			for (auto const& feed : m_db.feeds())
			{
				bool const due = interval > 0 && now - feed.checked_at >= interval;
				if (!due && !asked.count(feed.id)) continue;
				{
					std::lock_guard const inner(m_mutex);
					if (m_stop) return;
					m_busy.insert(feed.id);
				}
				update(feed);
				news = true;
				std::lock_guard const inner(m_mutex);
				m_busy.erase(feed.id);
			}
			if (news) apply_rules();
		}
		catch (std::exception const& e) { log("error", "rss", {{"error", e.what()}}); }
		lock.lock();
		m_wake.wait_for(lock, 20s, [this] { return m_stop || m_rules_changed || !m_due.empty(); });
	}
}

void rss::update(store::feed_row const& feed)
{
	std::string error, title = feed.title;
	try
	{
		auto parsed = parse_feed(fetch(feed.url, m_core.fetch_via()).body);
		if (!parsed.title.empty()) title = parsed.title;
		std::int64_t const now = std::time(nullptr);
		// Newest last, so that the newest gets the highest id even without dates.
		for (auto e = parsed.items.rbegin(); e != parsed.items.rend(); ++e)
			m_db.insert_feed_item(feed.id, {0, feed.id, e->guid, e->title, e->url, e->published ? e->published : now, 0, ""});
		m_db.trim_feed(feed.id, 1000);
	}
	catch (api_error const& e) { error = e.what(); }
	if (!error.empty()) log("warn", "cannot read a feed", {{"id", feed.id}, {"error", error}});
	m_db.set_feed_checked(feed.id, title, std::time(nullptr), error);
}

void rss::apply_rules()
{
	json::array rules;
	{
		std::lock_guard const lock(m_mutex);
		rules = m_rules;
	}
	for (auto const& item : m_db.feed_items(std::nullopt))
	{
		// 3 failed attempts are enough; the user can still add the item by hand.
		if (item.state == store::item_added || item.state <= -3) continue;
		for (auto const& r : rules)
		{
			auto const& rule = r.as_object();
			if (!rule.at("enabled").as_bool()) continue;
			auto const& only = rule.at("feeds").as_array();
			if (!only.empty() && std::find(only.begin(), only.end(), json::value(item.feed)) == only.end()) continue;
			if (!filter_matches(rule.at("filter").as_string(), item.title)) continue;
			std::string const name(rule.at("name").as_string());
			std::string const episode = rule.at("once_per_episode").as_bool() ? episode_of(item.title) : "";
			if (!episode.empty() && m_db.has_episode(name, episode))
			{
				m_db.set_item_state(item.id, store::item_added, "");
				break;
			}
			json::object add{{"url", item.url}, {"paused", rule.at("paused")}, {"label", rule.at("label")}};
			if (!rule.at("save_path").as_string().empty()) add["save_path"] = rule.at("save_path");
			try
			{
				m_core.add(add);
				log("info", "rule added a torrent", {{"rule", name}, {"title", item.title}});
			}
			catch (api_error const& e)
			{
				if (e.code != "duplicate")
				{
					log("warn", "rule cannot add a torrent", {{"rule", name}, {"title", item.title}, {"error", e.what()}});
					m_db.set_item_state(item.id, item.state - 1, e.what());
					break;
				}
			}
			m_db.set_item_state(item.id, store::item_added, "");
			if (!episode.empty()) m_db.add_episode(name, episode);
			break;
		}
		std::lock_guard const lock(m_mutex);
		if (m_stop) return;
	}
}

json::object rss::to_json(store::feed_row const& f)
{
	std::lock_guard const lock(m_mutex);
	return {{"id", f.id}, {"url", f.url}, {"title", f.title.empty() ? f.url : f.title}, {"checked_at", f.checked_at},
		{"error", f.error.empty() ? json::value(nullptr) : json::value(f.error)},
		{"updating", m_busy.count(f.id) > 0 || m_due.count(f.id) > 0}};
}

json::array rss::feeds()
{
	json::array a;
	for (auto const& f : m_db.feeds()) a.push_back(to_json(f));
	return a;
}

json::object rss::add_feed(json::object const& r)
{
	only_keys(r, {"url"});
	std::string const url = r.contains("url") ? text(r, "url") : "";
	if (url.rfind("http://", 0) != 0 && url.rfind("https://", 0) != 0)
		throw api_error(400, "invalid_url", "a feed needs an http or https address");
	std::int64_t const id = m_db.insert_feed(url);
	if (!id) throw api_error(409, "duplicate", "this feed is already in the list");
	refresh(id);
	return to_json({id, url, "", 0, ""});
}

json::object rss::patch_feed(std::int64_t id, json::object const& r)
{
	only_keys(r, {"url"});
	std::string const url = r.contains("url") ? text(r, "url") : "";
	if (url.rfind("http://", 0) != 0 && url.rfind("https://", 0) != 0)
		throw api_error(400, "invalid_url", "a feed needs an http or https address");
	if (!m_db.set_feed_url(id, url)) throw api_error(404, "not_found", "no such feed");
	refresh(id);
	return to_json({id, url, "", 0, ""});
}

void rss::remove_feed(std::int64_t id)
{
	if (!m_db.remove_feed(id)) throw api_error(404, "not_found", "no such feed");
}

void rss::refresh(std::int64_t id)
{
	auto const all = m_db.feeds();
	if (std::none_of(all.begin(), all.end(), [&](auto const& f) { return f.id == id; }))
		throw api_error(404, "not_found", "no such feed");
	{
		std::lock_guard const lock(m_mutex);
		m_due.insert(id);
	}
	m_wake.notify_all();
}

json::array rss::items(std::int64_t id)
{
	json::array a;
	for (auto const& i : m_db.feed_items(id))
		a.push_back(json::object{{"id", i.id}, {"title", i.title}, {"url", i.url}, {"published", i.published},
			{"added", i.state == store::item_added}, {"error", i.error.empty() ? json::value(nullptr) : json::value(i.error)}});
	return a;
}

json::array rss::rules()
{
	std::lock_guard const lock(m_mutex);
	return m_rules;
}

json::array rss::set_rules(json::value const& request)
{
	if (!request.is_array()) throw api_error(400, "invalid_request", "the body must be an array of rules");
	json::array rules;
	std::set<std::string> names;
	for (auto const& v : request.get_array())
	{
		if (!v.is_object()) throw api_error(400, "invalid_request", "a rule must be an object");
		auto const& r = v.get_object();
		only_keys(r, {"name", "enabled", "filter", "feeds", "label", "save_path", "paused", "once_per_episode"});
		json::object rule{{"name", r.contains("name") ? text(r, "name") : ""}, {"enabled", !r.contains("enabled") || boolean(r, "enabled")},
			{"filter", r.contains("filter") ? text(r, "filter") : ""}, {"feeds", json::array{}},
			{"label", r.contains("label") ? text(r, "label") : ""},
			{"save_path", r.contains("save_path") && !text(r, "save_path").empty() ? absolute_path(r, "save_path") : ""},
			{"paused", r.contains("paused") && boolean(r, "paused")},
			{"once_per_episode", r.contains("once_per_episode") && boolean(r, "once_per_episode")}};
		std::string const name(rule.at("name").as_string());
		if (name.empty() || !names.insert(name).second) throw api_error(400, "invalid_request", "every rule needs its own name");
		if (r.contains("feeds"))
		{
			if (!r.at("feeds").is_array()) throw api_error(400, "invalid_request", "feeds must be an array of ids");
			for (auto const& f : r.at("feeds").get_array())
			{
				if (!f.is_int64()) throw api_error(400, "invalid_request", "feeds must be an array of ids");
				rule["feeds"].as_array().push_back(f);
			}
		}
		rules.push_back(std::move(rule));
	}
	std::string const saved = json::serialize(rules);
	m_db.set("rss_rules", {saved.begin(), saved.end()});
	{
		std::lock_guard const lock(m_mutex);
		m_rules = rules;
		m_rules_changed = true;
	}
	m_wake.notify_all();
	return rules;
}

json::array rss::test(json::object const& r)
{
	only_keys(r, {"filter"});
	std::string const filter = r.contains("filter") ? text(r, "filter") : "";
	json::array titles;
	for (auto const& i : m_db.feed_items(std::nullopt))
		if (titles.size() < 200 && filter_matches(filter, i.title)) titles.push_back(json::value(i.title));
	return titles;
}

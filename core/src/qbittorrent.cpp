#include "qbittorrent.hpp"

#include <algorithm>
#include <filesystem>
#include <random>
#include <set>

using namespace std::chrono_literals;

namespace {

using form = std::multimap<std::string, std::string>;
using answer = qbittorrent::answer;

// What this claims to be. 2.11 is where "pause" became "stop"; both names are understood.
constexpr char const* api_version = "2.11.4";
constexpr char const* program_version = "v5.1.4";
constexpr std::int64_t no_eta = 8640000;

std::string lower(std::string s)
{
	std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return char(std::tolower(c)); });
	return s;
}

std::string unescape(std::string_view s)
{
	auto const hex = [](char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; };
	std::string out;
	for (std::size_t i = 0; i < s.size(); ++i)
	{
		if (s[i] == '%' && i + 2 < s.size() && hex(s[i + 1]) >= 0 && hex(s[i + 2]) >= 0)
		{
			out += char(hex(s[i + 1]) * 16 + hex(s[i + 2]));
			i += 2;
		}
		else out += s[i] == '+' ? ' ' : s[i];
	}
	return out;
}

// The non-empty parts between the separators.
std::vector<std::string_view> parts(std::string_view s, char separator)
{
	std::vector<std::string_view> list;
	while (!s.empty())
	{
		auto const n = std::min(s.find(separator), s.size());
		if (n) list.push_back(s.substr(0, n));
		s.remove_prefix(std::min(n + 1, s.size()));
	}
	return list;
}

void read_urlencoded(std::string_view s, form& out)
{
	for (auto const pair : parts(s, '&'))
	{
		auto const eq = pair.find('=');
		out.emplace(unescape(pair.substr(0, eq)), eq == pair.npos ? "" : valid_utf8(unescape(pair.substr(eq + 1))));
	}
}

// The value of `name` in a header such as: form-data; name="urls"; filename="x"
std::string parameter(std::string_view header, std::string const& name)
{
	std::string const key = name + "=";
	for (auto at = header.find(key); at != header.npos; at = header.find(key, at + 1))
	{
		if (at > 0 && header[at - 1] != ' ' && header[at - 1] != ';') continue; // the end of "filename="
		std::string_view const v = header.substr(at + key.size());
		if (v.starts_with('"')) return std::string(v.substr(1, v.find('"', 1) - 1));
		return std::string(v.substr(0, v.find_first_of("; \r")));
	}
	return {};
}

void read_multipart(std::string_view body, std::string const& boundary, form& out)
{
	if (boundary.empty()) return;
	std::string const mark = "--" + boundary;
	auto at = body.find(mark);
	while (at != body.npos)
	{
		at += mark.size();
		if (body.substr(at, 2) != "\r\n") return; // "--" follows the last part
		auto const data = body.find("\r\n\r\n", at), end = body.find("\r\n" + mark, at + 2);
		if (data == body.npos || end == body.npos || data > end) return;
		std::string const name = parameter(body.substr(at, data - at), "name");
		std::string_view const content = data + 4 <= end ? body.substr(data + 4, end - data - 4) : std::string_view{};
		if (!name.empty()) out.emplace(name, name == "torrents" ? std::string(content) : valid_utf8(content)); // those are binary
		at = end + 2;
	}
}

std::string value(form const& f, char const* key)
{
	auto const i = f.find(key);
	return i == f.end() ? std::string{} : i->second;
}

bool is_true(form const& f, char const* key)
{
	std::string const v = lower(value(f, key));
	return v == "true" || v == "1";
}

double number(form const& f, char const* key, double otherwise)
{
	try
	{
		std::string const s = value(f, key);
		std::size_t used = 0;
		double const v = std::stod(s, &used);
		return used == s.size() && v > -2e9 && v < 2e9 ? v : otherwise;
	}
	catch (std::exception const&) { return otherwise; }
}

// Percent and minutes as in engine::patch(). 0 would mean "never stop" there, but means "stop at once" here.
json::object share_limits(form const& f)
{
	double const ratio = number(f, "ratioLimit", -2), minutes = number(f, "seedingTimeLimit", -2);
	return {{"seed_ratio_limit", std::int64_t(ratio < 0 ? std::max(ratio, -2.0) : std::clamp(ratio * 100 + 0.5, 1.0, 1e6))},
		{"seed_time_limit", std::int64_t(minutes < 0 ? std::max(minutes, -2.0) : std::max(minutes, 1.0))}};
}

std::string hash_of(json::object const& t)
{
	if (t.at("info_hash_v1").is_string()) return std::string(t.at("info_hash_v1").as_string());
	return t.at("info_hash_v2").is_string() ? std::string(t.at("info_hash_v2").as_string()).substr(0, 40) : "";
}

char const* state_of(json::object const& t)
{
	std::string_view const s = t.at("state").as_string();
	bool const done = t.at("has_metadata").as_bool() && t.at("done").as_int64() >= t.at("size").as_int64();
	if (s == "error") return "error";
	if (s == "checking") return done ? "checkingUP" : "checkingDL";
	if (s == "paused") return done ? "stoppedUP" : "stoppedDL";
	if (s == "queued") return done ? "queuedUP" : "queuedDL";
	if (s == "metadata") return "metaDL";
	if (s == "downloading") return t.at("download_rate").as_int64() > 0 || done ? "downloading" : "stalledDL";
	return t.at("upload_rate").as_int64() > 0 ? "uploading" : "stalledUP";
}

json::object convert(json::object const& t)
{
	std::int64_t const size = t.at("size").as_int64(), done = t.at("done").as_int64(), uploaded = t.at("uploaded").as_int64();
	std::int64_t const base = std::max(t.at("downloaded").as_int64(), done), limit = t.at("seed_ratio_limit").as_int64();
	double const ratio_limit = limit < 0 ? double(limit) : double(limit) / 100;
	std::string const path(t.at("save_path").as_string()), name(t.at("name").as_string());
	auto const or_else = [&](char const* key, json::value const& otherwise) { return t.at(key).is_null() ? otherwise : t.at(key); };
	json::object o;
	o["hash"] = hash_of(t);
	o["infohash_v1"] = or_else("info_hash_v1", "");
	o["infohash_v2"] = or_else("info_hash_v2", "");
	o["name"] = name;
	o["state"] = state_of(t);
	o["category"] = t.at("label");
	o["tags"] = "";
	o["size"] = size;
	o["total_size"] = size;
	o["completed"] = done;
	o["amount_left"] = size - done;
	o["progress"] = t.at("progress");
	o["downloaded"] = t.at("downloaded");
	o["uploaded"] = uploaded;
	o["dlspeed"] = t.at("download_rate");
	o["upspeed"] = t.at("upload_rate");
	o["eta"] = or_else("eta", no_eta);
	o["ratio"] = base > 0 ? double(uploaded) / double(base) : 0.0;
	o["ratio_limit"] = ratio_limit;
	o["max_ratio"] = ratio_limit;
	o["seeding_time"] = t.at("seeding_time");
	o["seeding_time_limit"] = t.at("seed_time_limit");
	o["max_seeding_time"] = t.at("seed_time_limit");
	o["inactive_seeding_time_limit"] = -2;
	o["max_inactive_seeding_time"] = -2;
	o["num_seeds"] = t.at("seeds");
	o["num_leechs"] = std::int64_t(t.at("peers").to_number<int>() - t.at("seeds").to_number<int>());
	o["priority"] = std::max(t.at("queue_position").to_number<int>() + 1, 0);
	o["added_on"] = t.at("added_at");
	o["completion_on"] = or_else("completed_at", -1);
	o["last_activity"] = t.at("last_activity");
	o["save_path"] = path;
	o["download_path"] = "";
	o["content_path"] = (std::filesystem::path(path) / name).make_preferred().string();
	o["root_path"] = "";
	o["seq_dl"] = t.at("sequential");
	o["super_seeding"] = t.at("super_seeding");
	o["f_l_piece_prio"] = false;
	o["force_start"] = false;
	o["auto_tmm"] = false;
	o["magnet_uri"] = "magnet:?xt=urn:btih:" + hash_of(t);
	return o;
}

bool matches(std::string const& filter, json::object const& o)
{
	std::string_view const s = o.at("state").as_string();
	bool const stopped = s.starts_with("stopped"), done = s.ends_with("UP") || s == "uploading", stalled = s.starts_with("stalled");
	bool const active = o.at("dlspeed").to_number<std::int64_t>() > 0 || o.at("upspeed").to_number<std::int64_t>() > 0;
	if (filter == "downloading") return !done && s != "error";
	if (filter == "seeding") return done && !stopped;
	if (filter == "completed") return done;
	if (filter == "stopped" || filter == "paused") return stopped;
	if (filter == "running" || filter == "resumed") return !stopped;
	if (filter == "active") return active;
	if (filter == "inactive") return !active;
	if (filter == "stalled") return stalled;
	if (filter == "stalled_uploading") return stalled && done;
	if (filter == "stalled_downloading") return stalled && !done;
	if (filter == "checking") return s.starts_with("checking");
	if (filter == "errored") return s == "error";
	return true;
}

answer as_json(json::value const& v) { return {200, to_text(v), "application/json", {}}; }
answer plain(std::string const& body, int status = 200) { return {status, valid_utf8(body), "text/plain; charset=utf-8", {}}; }

json::object transfer(json::object const& status)
{
	return {{"dl_info_speed", status.at("download_rate")}, {"up_info_speed", status.at("upload_rate")}, {"dht_nodes", status.at("dht_nodes")},
		{"connection_status", status.at("offline").as_bool() ? "disconnected" : "connected"}};
}

} // namespace

answer qbittorrent::handle(question const& q)
{
	form f;
	read_urlencoded(q.query, f);
	if (q.post)
	{
		if (q.content_type.starts_with("multipart/form-data")) read_multipart(q.body, parameter(q.content_type, "boundary"), f);
		else read_urlencoded(q.body, f);
	}
	try
	{
		auto const& path = q.path;
		if (path == "auth/login") return q.post ? log_in(f) : plain("Method Not Allowed", 405);
		if (!q.has_token && !logged_in(q.cookie)) return plain("Forbidden", 403);
		if (path == "auth/logout")
		{
			std::lock_guard const lock(m_mutex);
			m_sessions.erase(parameter(q.cookie, "SID"));
			return plain("");
		}
		if (path == "app/version") return plain(program_version);
		if (path == "app/webapiVersion") return plain(api_version);
		if (path == "app/buildInfo") return as_json({{"libtorrent", m_core.status().at("libtorrent")}, {"bitness", 64}});
		if (path == "app/defaultSavePath") return plain(std::string(m_core.get_settings().at("download_dir").as_string()));
		if (path == "app/preferences") return as_json(preferences());
		if (path == "app/setPreferences" && q.post)
		{
			// Only what has the same meaning here. qBittorrent ignores keys that it does not know, so this does too.
			json::value const wanted = json::parse(value(f, "json"));
			json::object next;
			for (auto const& [theirs, ours] : std::initializer_list<std::pair<char const*, char const*>>{{"save_path", "download_dir"},
					{"dl_limit", "download_rate_limit"}, {"up_limit", "upload_rate_limit"}, {"listen_port", "listen_port"}, {"dht", "dht"},
					{"pex", "pex"}, {"lsd", "lsd"}})
				if (auto const* const v = wanted.as_object().if_contains(theirs)) next[ours] = *v;
			m_core.patch_settings(next, "qbittorrent");
			return plain("");
		}
		if (path == "transfer/info") return as_json(transfer(m_core.status()));
		if (path == "transfer/speedLimitsMode") return plain(m_core.get_settings().at("alt_speed").as_bool() ? "1" : "0");
		if (path == "sync/maindata") return as_json(main_data());
		if (!path.starts_with("torrents/")) return plain("Not Found", 404);

		std::string_view const action = path.substr(path.find('/') + 1);
		if (action == "info") return as_json(info(f));
		if (action == "properties") return as_json(properties(one(f)));
		if (action == "trackers") return as_json(trackers(one(f)));
		if (action == "files") return as_json(files(one(f)));
		if (action == "categories") return as_json(categories());
		if (action == "tags" || action == "webseeds") return as_json(json::array{});
		if (action == "count") return plain(std::to_string(m_core.list().size()));
		if (!q.post) return plain("Method Not Allowed", 405);
		return action == "add" ? add(f) : change(action, f);
	}
	catch (api_error const& e) { return plain(e.what(), e.status); }
	catch (boost::system::system_error const&) { return plain("Bad Request", 400); } // JSON that is none
}

answer qbittorrent::log_in(form const& f)
{
	std::string const given = value(f, "password");
	unsigned diff = given.size() == m_token.size() ? 0 : 1; // the time must not tell where the first difference is
	for (std::size_t i = 0; i < given.size(); ++i) diff |= unsigned(given[i] ^ m_token[i % m_token.size()]);
	if (diff) return plain("Fails.");
	std::random_device random;
	std::string id;
	for (int i = 0; i < 40; ++i) id += "0123456789abcdef"[random() & 15];
	std::lock_guard const lock(m_mutex);
	auto const now = std::chrono::steady_clock::now();
	std::erase_if(m_sessions, [&](auto const& s) { return now - s.second > 1h; });
	if (m_sessions.size() >= 200)
		m_sessions.erase(std::min_element(m_sessions.begin(), m_sessions.end(), [](auto const& a, auto const& b) { return a.second < b.second; }));
	m_sessions[id] = now;
	answer a = plain("Ok.");
	a.cookie = "SID=" + id + "; HttpOnly; SameSite=Strict; path=/";
	return a;
}

bool qbittorrent::logged_in(std::string_view cookie)
{
	std::lock_guard const lock(m_mutex);
	auto const i = m_sessions.find(parameter(cookie, "SID"));
	auto const now = std::chrono::steady_clock::now();
	if (i == m_sessions.end() || now - i->second > 1h) return false;
	i->second = now;
	return true;
}

std::vector<std::int64_t> qbittorrent::chosen(form const& f, char const* key)
{
	std::string const wanted = lower(value(f, key));
	auto const list = parts(wanted, '|');
	std::set<std::string, std::less<>> const hashes(list.begin(), list.end());
	std::vector<std::int64_t> ids;
	for (auto const& t : m_core.list())
		if (wanted == "all" || hashes.count(hash_of(t.as_object()))) ids.push_back(t.at("id").as_int64());
	return ids;
}

std::int64_t qbittorrent::one(form const& f)
{
	auto const ids = chosen(f, "hash");
	if (ids.size() != 1) throw api_error(404, "not_found", "Not Found");
	return ids[0];
}

json::array qbittorrent::info(form const& f)
{
	std::string const filter = value(f, "filter"), sort = value(f, "sort"), category = value(f, "category");
	if (!value(f, "tag").empty()) return {}; // there are no tags
	bool const by_category = f.count("category") > 0, by_hash = !value(f, "hashes").empty();
	auto const ids = by_hash ? chosen(f, "hashes") : std::vector<std::int64_t>{};
	std::vector<json::object> list;
	for (auto const& v : m_core.list())
	{
		auto const& t = v.as_object();
		if (by_category && t.at("label").as_string() != category) continue;
		if (by_hash && std::find(ids.begin(), ids.end(), t.at("id").as_int64()) == ids.end()) continue;
		if (json::object o = convert(t); matches(filter, o)) list.push_back(std::move(o));
	}
	if (!list.empty() && list[0].contains(sort))
		std::stable_sort(list.begin(), list.end(), [&](json::object const& a, json::object const& b) {
			auto const &x = a.at(sort), &y = b.at(sort);
			if (x.is_string() && y.is_string()) return x.as_string() < y.as_string();
			if (x.is_number() && y.is_number()) return x.to_number<double>() < y.to_number<double>();
			return x.is_bool() && y.is_bool() && !x.as_bool() && y.as_bool();
		});
	if (is_true(f, "reverse")) std::reverse(list.begin(), list.end());
	auto const count = std::int64_t(list.size()), limit = std::int64_t(number(f, "limit", 0));
	auto from = std::int64_t(number(f, "offset", 0));
	if (from < 0) from = std::max<std::int64_t>(count + from, 0);
	json::array a;
	for (auto i = from; i < count && (limit <= 0 || i < from + limit); ++i) a.push_back(std::move(list[std::size_t(i)]));
	return a;
}

json::object qbittorrent::properties(std::int64_t id)
{
	json::object const t = m_core.get(id), all = convert(t), pieces = m_core.pieces(id);
	auto const limit = [&](char const* key) { return t.at(key).to_number<int>() > 0 ? t.at(key) : json::value(-1); };
	json::object o;
	for (auto const key : {"hash", "infohash_v1", "infohash_v2", "name", "save_path", "seeding_time", "eta"}) o[key] = all.at(key);
	o["total_size"] = all.at("size");
	o["addition_date"] = all.at("added_on");
	o["completion_date"] = all.at("completion_on");
	o["share_ratio"] = all.at("ratio");
	o["dl_speed"] = all.at("dlspeed");
	o["up_speed"] = all.at("upspeed");
	o["total_downloaded"] = all.at("downloaded");
	o["total_uploaded"] = all.at("uploaded");
	o["dl_limit"] = limit("download_limit");
	o["up_limit"] = limit("upload_limit");
	o["seeds"] = t.at("seeds");
	o["peers"] = all.at("num_leechs");
	o["piece_size"] = pieces.at("piece_size");
	o["pieces_num"] = pieces.at("count");
	return o;
}

json::array qbittorrent::trackers(std::int64_t id)
{
	json::array a;
	for (auto const& t : m_core.trackers(id))
	{
		std::string_view const s = t.at("state").as_string();
		a.push_back(json::object{{"url", t.at("url")}, {"tier", t.at("tier")}, {"msg", t.at("message")},
			{"status", s == "working" ? 2 : s == "updating" ? 3 : s == "error" ? 4 : 1}});
	}
	return a;
}

json::array qbittorrent::files(std::int64_t id)
{
	json::array a;
	for (auto const& x : m_core.files(id))
	{
		std::string name(x.at("path").as_string());
		std::replace(name.begin(), name.end(), '\\', '/');
		auto const size = x.at("size").to_number<std::int64_t>(), done = x.at("done").to_number<std::int64_t>();
		int const priority = x.at("priority").to_number<int>();
		a.push_back(json::object{{"index", x.at("index")}, {"name", name}, {"size", size}, {"progress", size ? double(done) / double(size) : 1.0},
			{"priority", priority == 0 ? 0 : priority <= 4 ? 1 : priority < 7 ? 6 : 7}});
	}
	return a;
}

json::object qbittorrent::preferences()
{
	json::object const s = m_core.get_settings();
	auto const ratio = s.at("seed_ratio_limit").as_int64(), minutes = s.at("seed_time_limit").as_int64();
	json::object o;
	o["save_path"] = s.at("download_dir");
	o["temp_path_enabled"] = false;
	o["max_ratio_enabled"] = ratio > 0;
	o["max_ratio"] = ratio > 0 ? double(ratio) / 100 : -1.0;
	o["max_seeding_time_enabled"] = minutes > 0;
	o["max_seeding_time"] = minutes > 0 ? minutes : -1;
	o["max_inactive_seeding_time_enabled"] = false;
	o["max_inactive_seeding_time"] = -1;
	o["max_ratio_act"] = 0; // stop the torrent
	o["queueing_enabled"] = true;
	for (auto const& [theirs, ours] : std::initializer_list<std::pair<char const*, char const*>>{{"max_active_downloads", "active_downloads"},
			{"max_active_uploads", "active_seeds"}, {"max_active_torrents", "active_limit"}, {"listen_port", "listen_port"},
			{"dl_limit", "download_rate_limit"}, {"up_limit", "upload_rate_limit"}, {"alt_dl_limit", "alt_download_rate_limit"},
			{"alt_up_limit", "alt_upload_rate_limit"}, {"dht", "dht"}, {"pex", "pex"}, {"lsd", "lsd"}})
		o[theirs] = s.at(ours);
	return o;
}

json::object qbittorrent::main_data()
{
	json::object torrents;
	for (auto const& t : m_core.list())
	{
		json::object o = convert(t.as_object());
		std::string const hash(o.at("hash").as_string());
		o.erase("hash");
		torrents[hash] = std::move(o);
	}
	json::object state = transfer(m_core.status());
	state["use_alt_speed_limits"] = m_core.get_settings().at("alt_speed");
	// Always the whole state; clients have to be able to handle that.
	return {{"rid", 1}, {"full_update", true}, {"torrents", std::move(torrents)}, {"categories", categories()}, {"tags", json::array{}},
		{"server_state", std::move(state)}};
}

json::object qbittorrent::saved_categories()
{
	auto const saved = m_db.get("qbt_categories");
	return saved ? json::parse(std::string_view(saved->data(), saved->size())).as_object() : json::object{};
}

// Labels are the categories. Those without a torrent, and the folders, only exist for this API.
json::object qbittorrent::categories()
{
	json::object all;
	for (auto const& kv : saved_categories()) all[kv.key()] = json::object{{"name", kv.key()}, {"savePath", kv.value()}};
	for (auto const& t : m_core.list())
		if (auto const& label = t.at("label").as_string(); !label.empty() && !all.contains(label))
			all[label] = json::object{{"name", label}, {"savePath", ""}};
	return all;
}

void qbittorrent::save_category(std::string const& name, std::string const* path)
{
	std::lock_guard const lock(m_mutex);
	json::object all = saved_categories();
	if (path) all[name] = *path;
	else all.erase(name);
	std::string const text = json::serialize(all);
	m_db.set("qbt_categories", {text.begin(), text.end()});
}

answer qbittorrent::add(form const& f)
{
	std::string const category = value(f, "category");
	std::string folder = value(f, "savepath");
	if (folder.empty())
		if (auto const all = saved_categories(); all.contains(category)) folder = std::string(all.at(category).as_string());
	json::object options;
	if (!folder.empty())
	{
		std::filesystem::path p(folder);
		if (p.is_relative()) p = std::filesystem::path(std::string(m_core.get_settings().at("download_dir").as_string())) / p;
		options["save_path"] = p.make_preferred().string();
	}
	if (!category.empty()) options["label"] = category;
	if (is_true(f, "stopped") || is_true(f, "paused")) options["paused"] = true;
	if (is_true(f, "sequentialDownload")) options["sequential"] = true;

	json::object limits;
	if (f.count("ratioLimit") || f.count("seedingTimeLimit")) limits = share_limits(f);
	if (double const v = number(f, "dlLimit", 0); v > 0) limits["download_limit"] = std::int64_t(v);
	if (double const v = number(f, "upLimit", 0); v > 0) limits["upload_limit"] = std::int64_t(v);

	std::vector<json::object> sources;
	for (auto [i, end] = f.equal_range("torrents"); i != end; ++i) sources.push_back({{"torrent", encode_base64(i->second)}});
	std::string const urls = value(f, "urls");
	for (auto line : parts(urls, '\n'))
	{
		line = line.substr(0, line.find_last_not_of(" \r\t") + 1);
		if (!line.empty()) sources.push_back({{line.starts_with("magnet:") ? "magnet" : "url", line}});
	}
	bool added = false, duplicates = !sources.empty();
	for (auto& source : sources)
	{
		for (auto const& kv : options) source[kv.key()] = kv.value();
		try
		{
			std::int64_t const id = m_core.add(source).at("id").as_int64();
			added = true;
			if (!limits.empty()) m_core.patch(id, limits);
		}
		catch (api_error const& e)
		{
			if (e.code != "duplicate") duplicates = false;
			log("warn", "a program could not add a torrent", {{"error", e.what()}});
		}
	}
	return added ? plain("Ok.") : plain("Fails.", duplicates ? 409 : 200);
}

answer qbittorrent::change(std::string_view action, form const& f)
{
	std::string const category = value(f, "category");
	if (action == "createCategory" || action == "editCategory")
	{
		if (category.empty()) return plain("Bad Request", 400);
		if (action == "createCategory" && categories().contains(category)) return plain("Conflict", 409);
		std::string const path = value(f, "savePath");
		save_category(category, &path);
		return plain("");
	}
	if (action == "removeCategories")
	{
		std::string const names = value(f, "categories");
		for (auto const name : parts(names, '\n'))
		{
			save_category(std::string(name), nullptr);
			for (auto const& t : m_core.list())
				if (t.at("label").as_string() == name) m_core.patch(t.at("id").as_int64(), {{"label", ""}});
		}
		return plain("");
	}
	if (action == "filePrio")
	{
		int const p = int(number(f, "priority", 1));
		std::string const ids = value(f, "id");
		json::object priorities;
		for (auto const i : parts(ids, '|')) priorities[i] = p <= 0 ? 0 : p == 1 ? 4 : p >= 7 ? 7 : 6;
		m_core.patch_files(one(f), {{"priorities", std::move(priorities)}});
		return plain("");
	}
	// Things that do not exist here and do no harm when they are missing.
	static std::set<std::string_view> const ignored{"createTags", "deleteTags", "addTags", "removeTags", "setAutoManagement", "toggleFirstLastPiecePrio"};
	if (ignored.count(action)) return plain("");

	json::object patch;
	if (action == "stop" || action == "pause") patch["paused"] = true;
	else if (action == "start" || action == "resume") patch["paused"] = false;
	else if (action == "setForceStart")
	{
		// The first place in the queue is what comes closest.
		if (is_true(f, "value")) patch = {{"paused", false}, {"queue", "top"}};
	}
	else if (action == "topPrio") patch["queue"] = "top";
	else if (action == "bottomPrio") patch["queue"] = "bottom";
	else if (action == "increasePrio") patch["queue"] = "up";
	else if (action == "decreasePrio") patch["queue"] = "down";
	else if (action == "setCategory")
	{
		if (!category.empty() && !categories().contains(category)) return plain("Conflict", 409);
		patch["label"] = category;
	}
	else if (action == "setLocation") patch["save_path"] = value(f, "location");
	else if (action == "setDownloadLimit") patch["download_limit"] = std::int64_t(std::max(number(f, "limit", 0), 0.0));
	else if (action == "setUploadLimit") patch["upload_limit"] = std::int64_t(std::max(number(f, "limit", 0), 0.0));
	else if (action == "setSuperSeeding") patch["super_seeding"] = is_true(f, "value");
	else if (action == "setShareLimits") patch = share_limits(f);
	else if (action != "delete" && action != "recheck" && action != "reannounce" && action != "toggleSequentialDownload") return plain("Not Found", 404);

	for (auto const id : chosen(f, "hashes"))
	{
		try
		{
			if (action == "delete") m_core.remove(id, is_true(f, "deleteFiles"));
			else if (action == "recheck") m_core.recheck(id);
			else if (action == "reannounce") m_core.reannounce(id);
			else if (action == "toggleSequentialDownload") m_core.patch(id, {{"sequential", !m_core.get(id).at("sequential").as_bool()}});
			else if (!patch.empty()) m_core.patch(id, patch);
		}
		catch (api_error const& e)
		{
			if (e.code != "not_found") throw; // removed in the meantime
		}
	}
	return plain("");
}

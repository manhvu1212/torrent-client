#include "watcher.hpp"
#include "request.hpp"

#include <algorithm>
#include <chrono>
#include <fstream>
#include <iterator>
#include <vector>

namespace fs = std::filesystem;
using namespace std::chrono_literals;
using clk = std::chrono::steady_clock;

namespace {

constexpr std::uintmax_t largest = 24 * 1024 * 1024; // as for uploads

bool is_torrent(fs::path const& p)
{
	std::string x = p.extension().string();
	std::transform(x.begin(), x.end(), x.begin(), [](unsigned char c) { return char(std::tolower(c)); });
	return x == ".torrent";
}

// Without a separator at the end, so that paths can be compared.
fs::path clean(std::string const& text)
{
	fs::path p = fs::path(text).lexically_normal();
	return p.has_filename() ? p : p.parent_path();
}

bool is_inside(fs::path const& p, fs::path const& folder)
{
	auto const [a, b] = std::mismatch(folder.begin(), folder.end(), p.begin(), p.end());
	return a == folder.end();
}

} // namespace

watcher::watcher(store& db, engine& core) : m_db(db), m_core(core)
{
	for (auto const& f : db.watched_files()) m_known[f.path] = {f.size, f.changed};
	m_thread = std::thread([this] { run(); });
}

watcher::~watcher()
{
	{
		std::lock_guard const lock(m_mutex);
		m_stop = true;
	}
	m_wake.notify_all();
	m_thread.join();
}

bool watcher::stopping()
{
	std::lock_guard const lock(m_mutex);
	return m_stop;
}

void watcher::run()
{
	while (true)
	{
		auto const begin = clk::now();
		try { scan(); }
		catch (std::exception const& e) { log("error", "watched folders", {{"error", e.what()}}); }
		// A slow drive is not kept busy all the time.
		auto const pause = std::clamp<clk::duration>((clk::now() - begin) * 20, 3s, 5min);
		std::unique_lock lock(m_mutex);
		if (m_wake.wait_for(lock, pause, [this] { return m_stop; })) return;
	}
}

void watcher::scan()
{
	json::object const settings = m_core.get_settings();
	std::vector<json::object> folders;
	for (auto const& f : settings.at("watch_folders").as_array()) folders.push_back(f.as_object());
	if (folders.empty() && m_known.empty()) return;

	// A folder inside another one has its own rules, so it comes first.
	auto const depth = [](json::object const& f) { fs::path const p = clean(std::string(f.at("path").as_string())); return std::distance(p.begin(), p.end()); };
	std::stable_sort(folders.begin(), folders.end(), [&](auto const& a, auto const& b) { return depth(a) > depth(b); });

	m_present.clear();
	m_visited.clear();
	std::vector<fs::path> unreadable;
	for (auto const& f : folders)
	{
		fs::path const root = clean(std::string(f.at("path").as_string()));
		std::string const target(f.at("save_path").as_string());
		if (!visit(f, {}, clean(target.empty() ? std::string(settings.at("download_dir").as_string()) : target))) unreadable.push_back(root);
		if (stopping()) return;
	}

	// Forget files that are gone, so that they count as new when they come back. A drive that is gone says nothing.
	for (auto i = m_known.begin(); i != m_known.end();)
	{
		if (m_present.count(i->first) || std::any_of(unreadable.begin(), unreadable.end(), [&](fs::path const& u) { return is_inside(i->first, u); }))
		{
			++i;
			continue;
		}
		m_db.forget_watched_file(i->first);
		i = m_known.erase(i);
	}
	std::erase_if(m_attempts, [&](auto const& a) { return !m_present.count(a.first); });
}

bool watcher::visit(json::object const& folder, fs::path const& below, fs::path const& target)
{
	fs::path const root = clean(std::string(folder.at("path").as_string())), here = below.empty() ? root : root / below;
	if (!m_visited.insert(here.string()).second) return true; // another entry has dealt with it
	std::error_code ec;
	std::vector<fs::path> files, folders;
	for (auto i = fs::directory_iterator(here, ec); !ec && i != fs::directory_iterator(); i.increment(ec))
	{
		std::error_code ignored;
		// Links are not followed: they can lead back up.
		if (i->is_symlink(ignored)) continue;
		if (i->is_directory(ignored)) folders.push_back(i->path());
		else if (is_torrent(i->path())) files.push_back(i->path());
	}
	if (ec) return false;
	std::sort(files.begin(), files.end());
	for (auto const& f : files)
	{
		if (stopping()) return true;
		try { take(folder, f, below, target.string()); }
		catch (std::exception const& e) { log("warn", "watched folders", {{"error", e.what()}}); } // for example a name that is not text
	}
	if (!folder.at("subfolders").as_bool() || here == target) return true;
	bool complete = true;
	for (auto const& f : folders)
	{
		// What has been downloaded can hold torrent files as well. Nobody asked for those.
		if (f == target) continue;
		if (stopping()) return true;
		try { complete = visit(folder, below / f.filename(), target) && complete; }
		catch (std::exception const& e)
		{
			log("warn", "watched folders", {{"error", e.what()}});
			complete = false;
		}
	}
	return complete;
}

void watcher::take(json::object const& folder, fs::path const& file, fs::path const& below, std::string const& target)
{
	std::string const path = file.string();
	std::error_code ec;
	auto const size = fs::file_size(file, ec);
	if (ec) return; // gone already
	auto const time = fs::last_write_time(file, ec);
	if (ec) return;
	stamp const now{std::int64_t(size), std::int64_t(time.time_since_epoch().count())};
	m_present.insert(path);
	if (auto const k = m_known.find(path); k != m_known.end() && k->second == now) return;

	auto const done = [&] {
		m_db.set_watched_file({path, now.first, now.second});
		m_known[path] = now;
		m_attempts.erase(path);
	};
	std::string problem;
	if (size > largest) problem = "the file is too large";
	else
	{
		std::ifstream in(file, std::ios::binary);
		std::string const body(std::istreambuf_iterator<char>(in), {});
		std::string save_path = target;
		if (folder.at("keep_folders").as_bool() && !below.empty()) save_path = (fs::path(target) / below).make_preferred().string();
		try
		{
			m_core.add({{"torrent", encode_base64(body)}, {"save_path", save_path}, {"label", folder.at("label")}, {"paused", folder.at("paused")}});
			log("info", "added from a watched folder", {{"file", path}});
			return done();
		}
		catch (api_error const& e)
		{
			if (e.code == "duplicate") return done();
			problem = e.what();
		}
	}
	// It may still be on its way.
	if (++m_attempts[path] < 4) return;
	log("warn", "cannot add a file of a watched folder", {{"file", path}, {"error", problem}});
	done();
}

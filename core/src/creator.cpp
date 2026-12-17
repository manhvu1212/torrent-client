#include "creator.hpp"
#include "engine.hpp"

#include <libtorrent/create_torrent.hpp>
#include <libtorrent/disk_interface.hpp>
#include <libtorrent/session.hpp>
#include <libtorrent/settings_pack.hpp>

#include <filesystem>
#include <vector>

namespace fs = std::filesystem;

namespace {

std::vector<std::string> strings(json::object const& r, char const* key)
{
	std::vector<std::string> list;
	if (!r.contains(key)) return list;
	if (!r.at(key).is_array()) throw api_error(400, "invalid_request", std::string(key) + " must be an array of strings");
	for (auto const& v : r.at(key).get_array())
	{
		if (!v.is_string()) throw api_error(400, "invalid_request", std::string(key) + " must be an array of strings");
		if (!v.get_string().empty()) list.emplace_back(v.get_string());
	}
	return list;
}

} // namespace

json::object creator::start(json::object const& r)
{
	only_keys(r, {"path", "kind", "trackers", "web_seeds", "comment", "private", "piece_size", "seed"});
	if (!r.contains("path")) throw api_error(400, "invalid_request", "path is required");
	fs::path path = absolute_path(r, "path");
	if (!path.has_filename()) path = path.parent_path(); // "C:\files\" means the folder
	std::error_code ec;
	if (!fs::exists(path, ec)) throw api_error(400, "invalid_request", "there is no such file or folder");

	std::string const kind = r.contains("kind") ? text(r, "kind") : "hybrid";
	lt::create_flags_t flags{};
	if (kind == "v1") flags = lt::create_torrent::v1_only;
	else if (kind == "v2") flags = lt::create_torrent::v2_only;
	else if (kind != "hybrid") throw api_error(400, "invalid_request", "kind must be v1, v2 or hybrid");
	auto const trackers = strings(r, "trackers"), web_seeds = strings(r, "web_seeds");
	std::string const comment = r.contains("comment") ? text(r, "comment") : "";
	bool const is_private = r.contains("private") && boolean(r, "private"), seed = r.contains("seed") && boolean(r, "seed");
	int const piece = r.contains("piece_size") ? integer(r.at("piece_size"), "piece_size", 0, 128 * 1024 * 1024) : 0;
	if (piece && (piece < 16 * 1024 || (piece & (piece - 1))))
		throw api_error(400, "invalid_request", "piece_size must be 0 (automatic) or a power of two from 16 KiB");

	std::lock_guard const control(m_control);
	if (status().at("state") == "running") throw api_error(409, "busy", "another torrent is being created");
	if (m_thread.joinable()) m_thread.join();
	m_cancel = false;
	m_done = m_total = 0;
	{
		std::lock_guard const lock(m_mutex);
		m_result = {{"state", "running"}, {"name", path.filename().string()}};
	}
	m_thread = std::thread([=, this] {
		json::object result{{"name", path.filename().string()}};
		try
		{
			auto files = lt::list_files(path.string(), [this](std::string const&) { return !m_cancel; }, flags);
			if (files.empty()) throw std::runtime_error("there are no files in this folder");
			lt::create_torrent t(std::move(files), piece, flags);
			m_total = t.num_pieces();
			for (std::size_t i = 0; i < trackers.size(); ++i) t.add_tracker(trackers[i], int(i));
			for (auto const& w : web_seeds) t.add_url_seed(w);
			if (!comment.empty()) t.set_comment(comment.c_str());
			t.set_creator((std::string("torrent-client/") + app_version).c_str());
			t.set_priv(is_private);
			lt::disk_interface* disk = nullptr;
			auto const make_disk = [&](lt::io_context& io, lt::settings_interface const& settings, lt::counters& counters) {
				auto made = lt::default_disk_io_constructor(io, settings, counters);
				disk = made.get();
				return made;
			};
			lt::error_code failure;
			lt::set_piece_hashes(t, path.parent_path().string(), lt::settings_pack{}, make_disk, [&](lt::piece_index_t const p) {
				m_done = static_cast<int>(p) + 1;
				if (!m_cancel) return;
				// An exception is the only way to leave this function early. It destroys what the hashing threads are working
				// with before it ends them, so they have to be ended first.
				disk->abort(true);
				throw std::runtime_error("cancelled");
			}, failure);
			if (failure) throw lt::system_error(failure);
			auto const buf = t.generate_buf();
			std::string const torrent = encode_base64({buf.begin(), buf.end()});
			if (seed) m_seed(torrent, path.parent_path().string());
			result["state"] = "done";
			result["torrent"] = torrent;
		}
		catch (std::exception const& e)
		{
			result["state"] = m_cancel ? "idle" : "failed";
			result["error"] = e.what();
		}
		std::lock_guard const lock(m_mutex);
		m_result = std::move(result);
	});
	return status();
}

json::object creator::status()
{
	std::lock_guard const lock(m_mutex);
	json::object o{{"state", m_result.at("state")}, {"name", nullptr}, {"progress", nullptr}, {"error", nullptr}, {"torrent", nullptr}};
	for (auto const& kv : m_result) o[kv.key()] = kv.value();
	if (o.at("state") == "running") o["progress"] = m_total > 0 ? double(m_done) / m_total : 0.0;
	return o;
}

void creator::cancel()
{
	std::lock_guard const control(m_control);
	m_cancel = true;
	if (m_thread.joinable()) m_thread.join();
	std::lock_guard const lock(m_mutex);
	m_result = {{"state", "idle"}};
}

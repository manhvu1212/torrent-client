#pragma once

#include "common.hpp"

#include <atomic>
#include <functional>
#include <mutex>
#include <thread>

// Makes one .torrent file at a time in the background: reading all data can take minutes.
class creator
{
public:
	// `seed` gets the finished file (base64) and the directory of the data when the user wants to share it at once.
	explicit creator(std::function<void(std::string const& torrent, std::string const& directory)> seed) : m_seed(std::move(seed)) {}
	~creator() { cancel(); }

	json::object start(json::object const& request);
	json::object status();
	void cancel();

private:
	std::function<void(std::string const&, std::string const&)> m_seed;
	std::mutex m_control; // start and cancel, one at a time
	std::mutex m_mutex;
	json::object m_result{{"state", "idle"}};
	std::atomic<int> m_done{0}, m_total{0};
	std::atomic<bool> m_cancel{false};
	std::thread m_thread;
};

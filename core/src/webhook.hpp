#pragma once

#include "engine.hpp"

#include <condition_variable>
#include <mutex>
#include <thread>

// Sends the notices of the engine (finished downloads, errors) to the address in the setting webhook_url.
class webhook
{
public:
	explicit webhook(engine& core);
	~webhook();

private:
	void run();
	bool sleep(std::chrono::seconds s); // false = time to end

	engine& m_core;
	std::mutex m_mutex;
	std::condition_variable m_wake;
	bool m_stop = false;
	std::thread m_thread;
};

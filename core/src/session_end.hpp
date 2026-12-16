#pragma once

#include <functional>
#include <memory>

// Windows: lets the core save its state when the user shuts down, restarts or signs out. Without it the process is
// simply killed, and the next start has to check the files of every unfinished torrent. Does nothing elsewhere.
class session_end
{
public:
	// `on_end` is called on another thread. Windows then waits (for about five seconds) until finished() was called.
	explicit session_end(std::function<void()> on_end);
	~session_end();
	void finished();

private:
	struct impl;
	std::unique_ptr<impl> m_impl;
};

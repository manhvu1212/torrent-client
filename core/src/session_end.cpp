#include "session_end.hpp"

#ifdef _WIN32

#include <condition_variable>
#include <mutex>
#include <thread>
#include <windows.h>

struct session_end::impl
{
	std::function<void()> on_end;
	std::mutex mutex;
	std::condition_variable changed;
	HWND window = nullptr;
	bool started = false, done = false;
	std::thread thread;

	static LRESULT CALLBACK proc(HWND h, UINT m, WPARAM w, LPARAM l)
	{
		auto* const self = reinterpret_cast<impl*>(GetWindowLongPtrW(h, GWLP_USERDATA));
		if (m == WM_ENDSESSION && w && self)
		{
			self->on_end();
			std::unique_lock lock(self->mutex);
			self->changed.wait_for(lock, std::chrono::seconds(30), [&] { return self->done; });
			return 0;
		}
		if (m == WM_CLOSE)
		{
			DestroyWindow(h);
			return 0;
		}
		if (m == WM_DESTROY) PostQuitMessage(0);
		return DefWindowProcW(h, m, w, l);
	}

	void run()
	{
		// Only top-level windows hear about the end of the session, so this is a normal window that is never shown.
		WNDCLASSW wc{};
		wc.lpfnWndProc = proc;
		wc.hInstance = GetModuleHandleW(nullptr);
		wc.lpszClassName = L"torrent-core-session";
		RegisterClassW(&wc);
		HWND const h = CreateWindowW(wc.lpszClassName, L"torrent-core", WS_OVERLAPPED, 0, 0, 0, 0, nullptr, nullptr, wc.hInstance, nullptr);
		if (h)
		{
			SetWindowLongPtrW(h, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
			ShutdownBlockReasonCreate(h, L"Saving the progress of downloads");
		}
		{
			std::lock_guard const lock(mutex);
			window = h;
			started = true;
		}
		changed.notify_all();
		MSG msg;
		while (h && GetMessageW(&msg, nullptr, 0, 0) > 0) DispatchMessageW(&msg);
	}
};

session_end::session_end(std::function<void()> on_end) : m_impl(std::make_unique<impl>())
{
	m_impl->on_end = std::move(on_end);
	m_impl->thread = std::thread([p = m_impl.get()] { p->run(); });
	std::unique_lock lock(m_impl->mutex);
	m_impl->changed.wait(lock, [&] { return m_impl->started; });
}

void session_end::finished()
{
	{
		std::lock_guard const lock(m_impl->mutex);
		m_impl->done = true;
	}
	m_impl->changed.notify_all();
}

session_end::~session_end()
{
	finished();
	if (m_impl->window) PostMessageW(m_impl->window, WM_CLOSE, 0, 0);
	m_impl->thread.join();
}

#else

struct session_end::impl {};
session_end::session_end(std::function<void()>) {}
session_end::~session_end() = default;
void session_end::finished() {}

#endif

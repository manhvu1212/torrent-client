#include "webhook.hpp"

using namespace std::chrono_literals;

webhook::webhook(engine& core) : m_core(core), m_thread([this] { run(); }) {}

webhook::~webhook()
{
	{
		std::lock_guard const lock(m_mutex);
		m_stop = true;
	}
	m_wake.notify_all();
	m_thread.join();
}

bool webhook::sleep(std::chrono::seconds s)
{
	std::unique_lock lock(m_mutex);
	return !m_wake.wait_for(lock, s, [this] { return m_stop; });
}

void webhook::run()
{
	std::int64_t last = 0;
	while (sleep(1s))
	{
		json::object const news = m_core.notices(last);
		last = news.at("last").as_int64();
		std::string const url(m_core.get_settings().at("webhook_url").as_string());
		if (url.empty()) continue;
		for (auto const& item : news.at("items").as_array())
		{
			auto const& n = item.as_object();
			json::object message{{"event", n.at("kind")}, {"name", n.at("name")}, {"torrent", nullptr}};
			try { message["torrent"] = m_core.get(n.at("id").as_int64()); }
			catch (std::exception const&) {} // removed in the meantime
			for (int attempt = 1;; ++attempt)
			{
				try
				{
					post_json(url, json::serialize(message), m_core.fetch_via());
					break;
				}
				catch (std::exception const& e)
				{
					// The address may hold a secret, so it is not logged.
					log("warn", "the webhook did not accept a message", {{"attempt", attempt}, {"error", e.what()}});
					if (attempt == 3) break;
					if (!sleep(attempt * 5s)) return;
				}
			}
		}
	}
}

// Both APIs with everything behind them: JSON, forms, uploads, torrent files, magnet links, settings.
// Input: requests that are separated by the byte 1. Each is "METHOD PATH", a line break and the body, for example
//   POST /api/v1/torrents
//   {"magnet": "..."}
// The line "RESTART" ends the core and starts it again with what it has saved.
// "#" in a path stands for the id of the newest torrent, "@" in a path or body for its hash. A body that begins with "--" is sent as multipart/form-data.

#include "core.hpp"

namespace {

void replace_all(std::string& s, char const c, std::string const& with)
{
	for (auto at = s.find(c); at != s.npos; at = s.find(c, at + with.size())) s.replace(at, 1, with);
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(std::uint8_t const* data, std::size_t size)
{
	static fuzz_core& f = *new fuzz_core;
	std::string_view input(reinterpret_cast<char const*>(data), size);
	bool restarted = false;
	for (int count = 0; count < 12 && !input.empty(); ++count)
	{
		auto const end = std::min(input.find('\1'), input.size());
		std::string_view const part = input.substr(0, end);
		input.remove_prefix(std::min(end + 1, input.size()));
		if (part == "RESTART" && !restarted)
		{
			f.restart();
			restarted = true; // it is slow
			continue;
		}
		auto const line = std::min(part.find('\n'), part.size()), space = part.substr(0, line).find(' ');
		if (space == part.npos) continue;

		std::string target(part.substr(space + 1, line - space - 1)), body(part.substr(std::min(line + 1, part.size())));
		json::array const torrents = f.core->list();
		std::string id = "1", hash = std::string(40, '0');
		if (!torrents.empty())
		{
			auto const& t = torrents.back().as_object();
			id = std::to_string(t.at("id").as_int64());
			auto const& h = t.at("info_hash_v1").is_string() ? t.at("info_hash_v1") : t.at("info_hash_v2");
			if (h.is_string()) hash = std::string(h.as_string()).substr(0, 40);
		}
		replace_all(target, '#', id);
		replace_all(target, '@', hash);
		if (target.find("/api/v2/") == 0) replace_all(body, '@', hash);

		request r;
		r.method_string(std::string(part.substr(0, space)));
		r.target(target);
		r.version(11);
		r.set(http::field::host, "127.0.0.1");
		r.set(http::field::authorization, std::string("Bearer ") + fuzz_core::token);
		if (body.substr(0, 2) == "--")
			r.set(http::field::content_type, "multipart/form-data; boundary=" + body.substr(2, std::min(body.find_first_of("\r\n"), body.size()) - 2));
		r.body() = body;
		response const answer = respond(f.ctx, r, entrance::local);
		if (answer.result_int() >= 500 && answer.body().find("\"internal\"") != std::string::npos) fuzz_core::fail("internal error for " + target, answer.body());
		if (answer[http::field::content_type] == "application/json" && !answer.body().empty()) fuzz_core::check_json(answer.body());
	}

	// What a page that is open now would get.
	f.core->unsubscribe(f.core->subscribe([](std::string const& message) { fuzz_core::check_json(message); }));

	// Back to the beginning.
	f.maker->cancel();
	for (auto const& t : f.core->list()) f.core->remove(t.as_object().at("id").as_int64(), false);
	for (auto const& x : f.feeds->feeds()) f.feeds->remove_feed(x.as_object().at("id").as_int64());
	if (!f.feeds->rules().empty()) f.feeds->set_rules(json::array{});
	json::object const now = f.core->get_settings(), wanted = fuzz_core::quiet();
	if (std::any_of(wanted.begin(), wanted.end(), [&](auto const& kv) { return now.at(kv.key()) != kv.value(); })) f.core->patch_settings(wanted);
	return 0;
}

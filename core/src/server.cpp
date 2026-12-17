#include "server.hpp"

#include "openapi.hpp"
#include "stream.hpp"

#include <libtorrent/hasher.hpp>

#include <boost/asio/as_tuple.hpp>
#include <boost/asio/co_spawn.hpp>
#include <boost/asio/detached.hpp>
#include <boost/asio/ip/host_name.hpp>
#include <boost/asio/steady_timer.hpp>
#include <boost/asio/strand.hpp>
#include <boost/asio/use_awaitable.hpp>
#include <boost/beast/core.hpp>
#include <boost/beast/http.hpp>
#include <boost/beast/websocket.hpp>

#include <deque>
#include <fstream>
#include <iterator>
#include <limits>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <vector>

namespace asio = boost::asio;
namespace beast = boost::beast;
namespace http = beast::http;
namespace websocket = beast::websocket;
using tcp = asio::ip::tcp;
using namespace std::chrono_literals;

namespace {

using request = http::request<http::string_body>;
using response = http::response<http::string_body>;
constexpr auto tuple_awaitable = asio::as_tuple(asio::use_awaitable);
constexpr std::uint64_t max_body = 32 * 1024 * 1024;

// Where a connection came in. `programs` only leads to the API of qBittorrent.
enum class entrance { local, network, remote, programs };

// A further port that the settings can open and close, see open_door().
struct door
{
	std::shared_ptr<tcp::acceptor> acceptor;
	int port = 0;
	std::string error;
};

struct context
{
	asio::io_context& io;
	engine& core;
	rss& feeds;
	creator& maker;
	qbittorrent& programs;
	server_options options;

	std::mutex doors_mutex;
	door remote_door, programs_door;

	context(asio::io_context& io_, engine& core_, rss& feeds_, creator& maker_, qbittorrent& programs_, server_options options_)
		: io(io_), core(core_), feeds(feeds_), maker(maker_), programs(programs_), options(std::move(options_)) {}
};

void open_doors(std::shared_ptr<context> const& ctx);
json::object remote_status(context& ctx);

bool same_secret(std::string_view a, std::string_view b)
{
	// The time must not depend on where the first difference is.
	unsigned diff = a.size() == b.size() ? 0 : 1;
	for (std::size_t i = 0; i < a.size(); ++i) diff |= unsigned(a[i] ^ (b.empty() ? 0 : b[i % b.size()]));
	return diff == 0;
}

// Players cannot send the token. They get an address with a key that opens this one file and nothing else.
std::string stream_key(context const& ctx, std::int64_t id, int index)
{
	auto const digest = [](std::string const& s) {
		lt::sha256_hash const h = lt::hasher256(s).final();
		std::string hex;
		for (auto const byte : h) hex += "0123456789abcdef"[byte >> 4], hex += "0123456789abcdef"[byte & 15];
		return hex;
	};
	return digest(ctx.options.token + digest(ctx.options.token + "/stream/" + std::to_string(id) + "/" + std::to_string(index)));
}

std::string url_encode(std::string_view s)
{
	std::string out;
	for (char const c : s)
	{
		auto const u = static_cast<unsigned char>(c);
		if ((u >= '0' && u <= '9') || (u >= 'A' && u <= 'Z') || (u >= 'a' && u <= 'z') || c == '-' || c == '.' || c == '_') out += c;
		else (out += '%') += {"0123456789ABCDEF"[u >> 4], "0123456789ABCDEF"[u & 15]};
	}
	return out;
}

bool has_token(context const& ctx, request const& r)
{
	std::string_view const h = r[http::field::authorization];
	constexpr std::string_view prefix = "Bearer ";
	return h.substr(0, prefix.size()) == prefix && same_secret(h.substr(prefix.size()), ctx.options.token);
}

// A web page can point its own host name at 127.0.0.1 (DNS rebinding); its requests then carry that name.
bool host_allowed(entrance const via, request const& r)
{
	if (via != entrance::local) return true; // `programs` wants a password or its cookie, which such a page does not have
	std::string_view host = r[http::field::host];
	if (auto const colon = host.rfind(':'); colon != host.npos && host.find(']', colon) == host.npos) host = host.substr(0, colon);
	return host == "127.0.0.1" || host == "localhost" || host == "[::1]";
}

response reply(request const& r, http::status status, json::value const& body)
{
	response res{status, r.version()};
	res.set(http::field::content_type, "application/json");
	res.set(http::field::cache_control, "no-store");
	res.keep_alive(r.keep_alive());
	if (status != http::status::no_content) res.body() = to_text(body);
	res.prepare_payload();
	return res;
}

response reply_error(request const& r, int status, std::string_view code, std::string_view message)
{
	return reply(r, http::int_to_status(unsigned(status)), {{"error", {{"code", code}, {"message", message}}}});
}

json::object body_of(request const& r)
{
	boost::system::error_code ec;
	json::value v = json::parse(r.body(), ec);
	if (ec || !v.is_object()) throw api_error(400, "invalid_json", "the body must be a JSON object");
	return std::move(v.as_object());
}

std::vector<std::string_view> split(std::string_view path)
{
	std::vector<std::string_view> parts;
	while (!path.empty())
	{
		auto const slash = path.find('/');
		if (slash != 0) parts.push_back(path.substr(0, slash));
		if (slash == path.npos) break;
		path.remove_prefix(slash + 1);
	}
	return parts;
}

std::int64_t parse_id(std::string_view s)
{
	if (s.empty() || s.size() > 18 || s.find_first_not_of("0123456789") != s.npos) throw api_error(404, "not_found", "no such torrent");
	return std::stoll(std::string(s));
}

// Everything below /api/v1. `p` is the path without that prefix.
response route(std::shared_ptr<context> const& shared, request const& r, std::vector<std::string_view> const& p, std::string_view query)
{
	context& ctx = *shared;
	auto& e = ctx.core;
	auto const method = r.method();
	bool const get = method == http::verb::get, post = method == http::verb::post, patch = method == http::verb::patch;
	auto ok = [&](json::value const& v) { return reply(r, http::status::ok, v); };
	auto empty = [&] { return reply(r, http::status::no_content, nullptr); };
	auto not_allowed = [&] { return reply_error(r, 405, "method_not_allowed", "this resource does not support this method"); };

	if (p.size() == 1 && p[0] == "status") return get ? ok(e.status()) : not_allowed();
	if (p.size() == 1 && p[0] == "settings")
	{
		if (!patch) return get ? ok(e.get_settings()) : not_allowed();
		// Who asks, as the client says it: letters only, short.
		std::string by(r["X-Client"]);
		if (by.empty() || by.size() > 20 || by.find_first_not_of("abcdefghijklmnopqrstuvwxyz-") != std::string::npos) by = "api";
		json::object const changed = e.patch_settings(body_of(r), by);
		open_doors(shared);
		return ok(changed);
	}
	if (p.size() == 1 && p[0] == "interfaces") return get ? ok(e.interfaces()) : not_allowed();
	if (p.size() == 1 && p[0] == "remote") return get ? ok(remote_status(ctx)) : not_allowed();
	if (p.size() == 1 && p[0] == "notices")
	{
		if (!get) return not_allowed();
		constexpr std::string_view key = "after=";
		std::string_view const after = query.substr(0, key.size()) == key ? query.substr(key.size()) : "";
		if (!query.empty() && (after.empty() || after.size() > 18 || after.find_first_not_of("0123456789") != after.npos))
			throw api_error(400, "invalid_request", "after must be a number");
		return ok(e.notices(after.empty() ? 0 : std::stoll(std::string(after))));
	}
	if (p.size() == 1 && p[0] == "create")
	{
		if (get) return ok(ctx.maker.status());
		if (post) return reply(r, http::status::accepted, ctx.maker.start(body_of(r)));
		if (method != http::verb::delete_) return not_allowed();
		ctx.maker.cancel();
		return empty();
	}
	if (p.size() == 1 && p[0] == "rules")
	{
		if (get) return ok(ctx.feeds.rules());
		if (method != http::verb::put) return not_allowed();
		boost::system::error_code ec;
		json::value const body = json::parse(r.body(), ec);
		if (ec) throw api_error(400, "invalid_json", "the body must be a JSON array");
		return ok(ctx.feeds.set_rules(body));
	}
	if (p.size() == 2 && p[0] == "rules" && p[1] == "test") return post ? ok(ctx.feeds.test(body_of(r))) : not_allowed();
	if (!p.empty() && p[0] == "feeds" && p.size() <= 3)
	{
		if (p.size() == 1) return get ? ok(ctx.feeds.feeds()) : post ? reply(r, http::status::created, ctx.feeds.add_feed(body_of(r))) : not_allowed();
		std::int64_t const id = parse_id(p[1]);
		if (p.size() == 2)
		{
			if (patch) return ok(ctx.feeds.patch_feed(id, body_of(r)));
			if (method != http::verb::delete_) return not_allowed();
			ctx.feeds.remove_feed(id);
			return empty();
		}
		if (p[2] == "items") return get ? ok(ctx.feeds.items(id)) : not_allowed();
		if (p[2] == "refresh")
		{
			if (!post) return not_allowed();
			ctx.feeds.refresh(id);
			return empty();
		}
	}
	if (p.size() == 1 && p[0] == "shutdown")
	{
		if (!post) return not_allowed();
		ctx.options.shutdown();
		return reply(r, http::status::accepted, json::object{});
	}
	if (p.size() == 1 && p[0] == "inspect") return post ? ok(e.inspect(body_of(r))) : not_allowed();
	if (!p.empty() && p[0] == "torrents")
	{
		if (p.size() == 1)
			return get ? ok(e.list()) : post ? reply(r, http::status::created, e.add(body_of(r))) : not_allowed();
		std::int64_t const id = parse_id(p[1]);
		if (p.size() == 2)
		{
			if (get) return ok(e.get(id));
			if (patch) return ok(e.patch(id, body_of(r)));
			if (method != http::verb::delete_) return not_allowed();
			if (!query.empty() && query != "delete_files=true" && query != "delete_files=false")
				throw api_error(400, "invalid_request", "delete_files must be true or false");
			e.remove(id, query == "delete_files=true");
			return empty();
		}
		if (p.size() == 5 && p[2] == "files" && p[4] == "play")
		{
			if (!post) return not_allowed();
			std::int64_t const index = parse_id(p[3]);
			auto const file = e.file(id, int(std::min<std::int64_t>(index, std::numeric_limits<int>::max())));
			e.prepare_stream(id, int(index));
			std::string const name = file.path.substr(file.path.find_last_of("/\\") + 1);
			return ok(json::object{{"path", "/stream/" + stream_key(ctx, id, int(index)) + "/" + std::to_string(id) + "/" + std::to_string(index) + "/" + url_encode(name)},
				{"name", name}, {"size", file.size}, {"type", media_type(name)}});
		}
		if (p.size() == 3)
		{
			if (p[2] == "files")
			{
				if (get) return ok(e.files(id));
				if (!patch) return not_allowed();
				e.patch_files(id, body_of(r));
				return empty();
			}
			if (p[2] == "pieces") return get ? ok(e.pieces(id)) : not_allowed();
			if (p[2] == "peers") return get ? ok(e.peers(id)) : not_allowed();
			if (p[2] == "trackers") return get ? ok(e.trackers(id)) : not_allowed();
			if (p[2] == "recheck" || p[2] == "reannounce")
			{
				if (!post) return not_allowed();
				p[2] == "recheck" ? e.recheck(id) : e.reannounce(id);
				return empty();
			}
		}
	}
	return reply_error(r, 404, "not_found", "no such resource");
}

// The user interface: plain files, no token needed. They hold no data; the page asks for the token itself.
response static_file(context const& ctx, request const& r, std::string_view target)
{
	static std::map<std::string, char const*> const types{{".html", "text/html; charset=utf-8"}, {".js", "text/javascript"},
		{".css", "text/css"}, {".svg", "image/svg+xml"}, {".png", "image/png"}, {".ico", "image/x-icon"},
		{".woff2", "font/woff2"}, {".json", "application/json"}, {".webmanifest", "application/manifest+json"}};
	auto const missing = [&] { return reply_error(r, 404, "not_found", "no such resource"); };
	if (ctx.options.web_root.empty()) return missing();
	if (r.method() != http::verb::get) return reply_error(r, 405, "method_not_allowed", "this resource does not support this method");
	// The build only produces simple names. Anything else, above all "..", ":" and "\\", is refused.
	if (target.empty() || target[0] != '/' || target.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_./") != target.npos
		|| target.find("..") != target.npos || target.find("//") != target.npos) // "//x" would become the absolute path "/x"
		return missing();
	bool const index = target == "/";
	std::filesystem::path file = ctx.options.web_root / (index ? "index.html" : std::string(target.substr(1)));
	file.make_preferred(); // a web root like \\?\C:\ui does not accept "/"
	auto const type = types.find(file.extension().string());
	std::ifstream in(file, std::ios::binary);
	if (type == types.end() || !in) return missing();
	response res{http::status::ok, r.version()};
	res.body().assign(std::istreambuf_iterator<char>(in), {});
	res.set(http::field::content_type, type->second);
	// File names in /assets/ contain a hash of the content.
	res.set(http::field::cache_control, target.substr(0, 8) == "/assets/" ? "public, max-age=31536000, immutable" : "no-cache");
	res.set("Content-Security-Policy", "default-src 'self'; img-src 'self' data:; media-src 'self' blob:; frame-ancestors 'none'; base-uri 'none'; form-action 'none'");
	res.set("X-Content-Type-Options", "nosniff");
	res.set("Referrer-Policy", "no-referrer");
	res.keep_alive(r.keep_alive());
	res.prepare_payload();
	return res;
}

response respond(std::shared_ptr<context> const& shared, request const& r, entrance const via)
{
	context& ctx = *shared;
	try
	{
		if (!host_allowed(via, r)) return reply_error(r, 403, "bad_host", "unexpected Host header");
		std::string_view target = r.target(), query;
		if (auto const q = target.find('?'); q != target.npos)
		{
			query = target.substr(q + 1);
			target = target.substr(0, q);
		}
		if (target == "/api/v1/openapi.json")
		{
			response res{http::status::ok, r.version()};
			res.set(http::field::content_type, "application/json");
			res.keep_alive(r.keep_alive());
			res.body().assign(reinterpret_cast<char const*>(openapi_json), sizeof(openapi_json));
			res.prepare_payload();
			return res;
		}
		constexpr std::string_view other_api = "/api/v2/";
		if (target.substr(0, other_api.size()) == other_api && ctx.core.get_settings().at("qbt_enabled").as_bool())
		{
			auto const a = ctx.programs.handle({r.method() == http::verb::post, target.substr(other_api.size()), query, r[http::field::content_type],
				r.body(), r[http::field::cookie], has_token(ctx, r)});
			response res{http::int_to_status(unsigned(a.status)), r.version()};
			res.set(http::field::content_type, a.type);
			res.set(http::field::cache_control, "no-store");
			res.set("X-Content-Type-Options", "nosniff");
			if (!a.cookie.empty()) res.set(http::field::set_cookie, a.cookie);
			res.keep_alive(r.keep_alive());
			res.body() = a.body;
			res.prepare_payload();
			return res;
		}
		if (via == entrance::programs) return reply_error(r, 404, "not_found", "this port only serves the qBittorrent API");
		auto parts = split(target);
		if (parts.empty() || parts[0] != "api") return static_file(ctx, r, target);
		if (parts.size() < 2 || parts[1] != "v1") return reply_error(r, 404, "not_found", "no such resource");
		if (!has_token(ctx, r)) return reply_error(r, 401, "unauthorized", "a valid bearer token is required");
		parts.erase(parts.begin(), parts.begin() + 2);
		return route(shared, r, parts, query);
	}
	catch (api_error const& e) { return reply_error(r, e.status, e.code, e.what()); }
	catch (lt::system_error const& e)
	{
		// The torrent was removed between looking it up and using it.
		if (e.code() == lt::errors::invalid_torrent_handle) return reply_error(r, 404, "not_found", "no such torrent");
		log("error", "request failed", {{"error", e.what()}});
		return reply_error(r, 500, "internal", e.what());
	}
	catch (std::exception const& e)
	{
		log("error", "request failed", {{"error", e.what()}});
		return reply_error(r, 500, "internal", "internal error, see the log");
	}
}

// GET /stream/<key>/<torrent>/<file>/<any name>
asio::awaitable<bool> serve_stream(std::shared_ptr<context> ctx, beast::tcp_stream& stream, request const& req, entrance const via)
{
	std::optional<response> refusal;
	try
	{
		std::string_view target = req.target();
		auto const p = split(target.substr(0, target.find('?')));
		if (!host_allowed(via, req)) throw api_error(403, "bad_host", "unexpected Host header");
		if (p.size() != 5) throw api_error(404, "not_found", "no such resource");
		std::int64_t const id = parse_id(p[2]), index = parse_id(p[3]);
		if (index > std::numeric_limits<int>::max() || !same_secret(p[1], stream_key(*ctx, id, int(index))))
			throw api_error(404, "not_found", "no such resource");
		co_return co_await serve_file(ctx->core, stream, req, id, int(index));
	}
	catch (api_error const& e) { refusal = reply_error(req, e.status, e.code, e.what()); }
	if (req.method() == http::verb::head) refusal->body().clear();
	stream.expires_after(60s);
	auto const [ec, n] = co_await http::async_write(stream, *refusal, tuple_awaitable);
	co_return !ec && refusal->keep_alive();
}

// One WebSocket client. Everything runs on the strand of its connection.
struct subscriber : std::enable_shared_from_this<subscriber>
{
	explicit subscriber(beast::tcp_stream stream) : ws(std::move(stream)), wake(ws.get_executor()) {}

	websocket::stream<beast::tcp_stream> ws;
	asio::steady_timer wake;
	std::deque<std::string> queue;
	bool closed = false;

	void push(std::string const& message)
	{
		asio::post(ws.get_executor(), [self = shared_from_this(), message] {
			if (self->closed) return;
			self->queue.push_back(message);
			// A client that does not read for a minute is dropped; it gets a fresh snapshot when it reconnects.
			if (self->queue.size() > 60) self->close();
			self->wake.cancel();
		});
	}

	void close()
	{
		closed = true;
		wake.cancel();
		beast::get_lowest_layer(ws).close();
	}

	asio::awaitable<void> write_loop()
	{
		while (!closed)
		{
			if (queue.empty())
			{
				wake.expires_after(1h);
				co_await wake.async_wait(tuple_awaitable);
				continue;
			}
			std::string const message = std::move(queue.front());
			queue.pop_front();
			auto const [ec, n] = co_await ws.async_write(asio::buffer(message), tuple_awaitable);
			if (ec) close();
		}
	}
};

asio::awaitable<void> serve_events(std::shared_ptr<context> ctx, beast::tcp_stream stream, request req, entrance const via)
{
	if (!host_allowed(via, req)) co_return;
	bool authorized = has_token(*ctx, req);
	auto const s = std::make_shared<subscriber>(std::move(stream));
	beast::get_lowest_layer(s->ws).expires_never();
	auto timeouts = websocket::stream_base::timeout::suggested(beast::role_type::server);
	timeouts.keep_alive_pings = true;
	timeouts.idle_timeout = 60s;
	s->ws.set_option(timeouts);
	s->ws.read_message_max(4096);
	if (auto const [ec] = co_await s->ws.async_accept(req, tuple_awaitable); ec) co_return;

	beast::flat_buffer buffer;
	if (!authorized)
	{
		// Browsers cannot set headers on a WebSocket, so the first message may carry the token instead.
		auto const [ec, n] = co_await s->ws.async_read(buffer, tuple_awaitable);
		if (ec) co_return;
		boost::system::error_code bad;
		json::value const v = json::parse(beast::buffers_to_string(buffer.data()), bad);
		auto const* const token = !bad && v.is_object() ? v.get_object().if_contains("token") : nullptr;
		authorized = token && token->is_string() && same_secret(std::string_view(token->get_string()), ctx->options.token);
		buffer.clear();
		if (!authorized)
		{
			co_await s->ws.async_close(websocket::close_reason(websocket::close_code::policy_error, "unauthorized"), tuple_awaitable);
			co_return;
		}
	}

	int const subscription = ctx->core.subscribe([weak = std::weak_ptr(s)](std::string const& message) {
		if (auto const alive = weak.lock()) alive->push(message);
	});
	asio::co_spawn(s->ws.get_executor(), [s] { return s->write_loop(); }, asio::detached);
	for (;;)
	{
		auto const [ec, n] = co_await s->ws.async_read(buffer, tuple_awaitable); // clients have nothing more to say
		if (ec) break;
		buffer.clear();
	}
	ctx->core.unsubscribe(subscription);
	s->close();
}

asio::awaitable<void> serve(std::shared_ptr<context> ctx, tcp::socket socket, entrance const via)
{
	beast::tcp_stream stream(std::move(socket));
	beast::flat_buffer buffer;
	for (;;)
	{
		http::request_parser<http::string_body> parser;
		parser.body_limit(max_body);
		stream.expires_after(60s);
		auto const [read_error, n] = co_await http::async_read(stream, buffer, parser, tuple_awaitable);
		if (read_error == http::error::body_limit)
		{
			auto res = reply_error(parser.get(), 413, "too_large", "the request body is too large");
			res.keep_alive(false);
			co_await http::async_write(stream, res, tuple_awaitable);
			break;
		}
		if (read_error) break;

		request req = parser.release();
		if (via != entrance::programs && websocket::is_upgrade(req) && req.target() == "/api/v1/events")
		{
			co_await serve_events(ctx, std::move(stream), std::move(req), via);
			co_return;
		}
		if (via != entrance::programs && req.target().substr(0, 8) == "/stream/")
		{
			if (!co_await serve_stream(ctx, stream, req, via)) break;
			continue;
		}
		response const res = respond(ctx, req, via);
		stream.expires_after(60s);
		auto const [write_error, written] = co_await http::async_write(stream, res, tuple_awaitable);
		if (write_error || !res.keep_alive()) break;
	}
	beast::error_code ignored;
	stream.socket().shutdown(tcp::socket::shutdown_send, ignored);
}

// Home networks, and the range that overlay networks such as Tailscale use.
bool is_private(asio::ip::address a)
{
	if (a.is_v6() && a.to_v6().is_v4_mapped()) a = asio::ip::make_address_v4(asio::ip::v4_mapped, a.to_v6());
	if (a.is_loopback()) return true;
	if (a.is_v6()) return a.to_v6().is_link_local() || (a.to_v6().to_bytes()[0] & 0xfe) == 0xfc;
	auto const b = a.to_v4().to_bytes();
	return b[0] == 10 || (b[0] == 172 && b[1] >= 16 && b[1] < 32) || (b[0] == 192 && b[1] == 168) || (b[0] == 169 && b[1] == 254)
		|| (b[0] == 100 && b[1] >= 64 && b[1] < 128);
}

asio::awaitable<void> accept(std::shared_ptr<context> ctx, std::shared_ptr<tcp::acceptor> acceptor, entrance const via)
{
	for (;;)
	{
		auto const strand = asio::make_strand(acceptor->get_executor());
		auto [ec, socket] = co_await acceptor->async_accept(strand, tuple_awaitable);
		if (ec == asio::error::operation_aborted) co_return;
		if (ec)
		{
			log("warn", "accept failed", {{"error", ec.message()}});
			asio::steady_timer pause(acceptor->get_executor(), 100ms); // for example out of file descriptors
			co_await pause.async_wait(tuple_awaitable);
			continue;
		}
		if (via == entrance::remote)
		{
			// The connection is not encrypted, so it is only offered where the home network ends.
			boost::system::error_code gone;
			auto const peer = socket.remote_endpoint(gone);
			if (gone || !is_private(peer.address())) continue;
		}
		asio::co_spawn(strand, serve(ctx, std::move(socket), via), [](std::exception_ptr e) {
			try { if (e) std::rethrow_exception(e); }
			catch (std::exception const& x) { log("error", "connection failed", {{"error", x.what()}}); }
		});
	}
}

// Makes a port match what the settings want; 0 = closed.
void open_door(std::shared_ptr<context> const& ctx, door& d, int const wanted, asio::ip::address_v4 const& address, entrance const via)
{
	if (wanted == d.port && (d.acceptor || !wanted)) return;
	if (d.acceptor) asio::post(d.acceptor->get_executor(), [old = d.acceptor] { boost::system::error_code ignored; old->close(ignored); });
	d = {nullptr, wanted, ""};
	if (!wanted) return;
	char const* const purpose = via == entrance::remote ? "other devices" : "programs that know qBittorrent";
	try
	{
		auto const acceptor = std::make_shared<tcp::acceptor>(asio::make_strand(ctx->io));
		acceptor->open(tcp::v4());
#ifndef _WIN32
		acceptor->set_option(tcp::acceptor::reuse_address(true));
#endif
		acceptor->bind({address, static_cast<unsigned short>(wanted)});
		acceptor->listen();
		d.acceptor = acceptor;
		asio::co_spawn(acceptor->get_executor(), accept(ctx, acceptor, via), asio::detached);
		log("info", "further port open", {{"port", wanted}, {"for", purpose}});
	}
	catch (boost::system::system_error const& e)
	{
		d.error = e.code().message();
		log("warn", "cannot open a further port", {{"port", wanted}, {"for", purpose}, {"error", d.error}});
	}
}

void open_doors(std::shared_ptr<context> const& ctx)
{
	json::object const s = ctx->core.get_settings();
	auto const port = [&](char const* enabled, char const* key) { return s.at(enabled).as_bool() ? int(s.at(key).as_int64()) : 0; };
	std::lock_guard const lock(ctx->doors_mutex);
	open_door(ctx, ctx->remote_door, port("remote_enabled", "remote_port"), asio::ip::address_v4::any(), entrance::remote);
	open_door(ctx, ctx->programs_door, port("qbt_enabled", "qbt_port"), asio::ip::address_v4::loopback(), entrance::programs);
}

json::object remote_status(context& ctx)
{
	auto const problem = [](door const& d) { return d.error.empty() ? json::value(nullptr) : json::value(d.error); };
	json::object o{{"addresses", json::array{}}};
	int port = 0;
	{
		std::lock_guard const lock(ctx.doors_mutex);
		o["open"] = ctx.remote_door.acceptor != nullptr;
		o["error"] = problem(ctx.remote_door);
		o["qbt_open"] = ctx.programs_door.acceptor != nullptr;
		o["qbt_error"] = problem(ctx.programs_door);
		if (!ctx.remote_door.acceptor) return o;
		port = ctx.remote_door.port;
	}
	json::array addresses;
	boost::system::error_code ec;
	tcp::resolver resolver(ctx.io);
	std::set<std::string> seen;
	for (auto const& r : resolver.resolve(tcp::v4(), asio::ip::host_name(ec), "", ec))
	{
		auto const a = r.endpoint().address();
		if (is_private(a) && !a.is_loopback() && seen.insert(a.to_string()).second)
			addresses.push_back(json::value("http://" + a.to_string() + ":" + std::to_string(port)));
	}
	o["addresses"] = std::move(addresses);
	return o;
}

} // namespace

tcp::endpoint start_server(asio::io_context& io, engine& e, rss& feeds, creator& maker, qbittorrent& programs, server_options options)
{
	auto const acceptor = std::make_shared<tcp::acceptor>(io);
	acceptor->open(options.listen.protocol());
#ifndef _WIN32
	// On Windows this option would let another program take over the port.
	acceptor->set_option(tcp::acceptor::reuse_address(true));
#endif
	acceptor->bind(options.listen);
	acceptor->listen();
	tcp::endpoint const bound = acceptor->local_endpoint();
	auto const ctx = std::make_shared<context>(io, e, feeds, maker, programs, std::move(options));
	asio::co_spawn(io, accept(ctx, acceptor, bound.address().is_loopback() ? entrance::local : entrance::network), asio::detached);
	open_doors(ctx);
	return bound;
}

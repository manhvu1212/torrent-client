#include "server.hpp"

#include "openapi.hpp"

#include <boost/asio/as_tuple.hpp>
#include <boost/asio/co_spawn.hpp>
#include <boost/asio/detached.hpp>
#include <boost/asio/steady_timer.hpp>
#include <boost/asio/strand.hpp>
#include <boost/asio/use_awaitable.hpp>
#include <boost/beast/core.hpp>
#include <boost/beast/http.hpp>
#include <boost/beast/websocket.hpp>

#include <deque>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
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

struct context
{
	engine& core;
	server_options options;
	bool loopback = true;
};

bool same_secret(std::string_view a, std::string_view b)
{
	// The time must not depend on where the first difference is.
	unsigned diff = a.size() == b.size() ? 0 : 1;
	for (std::size_t i = 0; i < a.size(); ++i) diff |= unsigned(a[i] ^ (b.empty() ? 0 : b[i % b.size()]));
	return diff == 0;
}

bool has_token(context const& ctx, request const& r)
{
	std::string_view const h = r[http::field::authorization];
	constexpr std::string_view prefix = "Bearer ";
	return h.substr(0, prefix.size()) == prefix && same_secret(h.substr(prefix.size()), ctx.options.token);
}

// A web page can point its own host name at 127.0.0.1 (DNS rebinding); its requests then carry that name.
bool host_allowed(context const& ctx, request const& r)
{
	if (!ctx.loopback) return true;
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
	if (status != http::status::no_content) res.body() = json::serialize(body);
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
response route(context& ctx, request const& r, std::vector<std::string_view> const& p, std::string_view query)
{
	auto& e = ctx.core;
	auto const method = r.method();
	bool const get = method == http::verb::get, post = method == http::verb::post, patch = method == http::verb::patch;
	auto ok = [&](json::value const& v) { return reply(r, http::status::ok, v); };
	auto empty = [&] { return reply(r, http::status::no_content, nullptr); };
	auto not_allowed = [&] { return reply_error(r, 405, "method_not_allowed", "this resource does not support this method"); };

	if (p.size() == 1 && p[0] == "status") return get ? ok(e.status()) : not_allowed();
	if (p.size() == 1 && p[0] == "settings")
		return get ? ok(e.get_settings()) : patch ? ok(e.patch_settings(body_of(r))) : not_allowed();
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
	if (target.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_./") != target.npos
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
	res.set("Content-Security-Policy", "default-src 'self'; img-src 'self' data:; frame-ancestors 'none'; base-uri 'none'; form-action 'none'");
	res.set("X-Content-Type-Options", "nosniff");
	res.set("Referrer-Policy", "no-referrer");
	res.keep_alive(r.keep_alive());
	res.prepare_payload();
	return res;
}

response respond(context& ctx, request const& r)
{
	try
	{
		if (!host_allowed(ctx, r)) return reply_error(r, 403, "bad_host", "unexpected Host header");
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
		auto parts = split(target);
		if (parts.empty() || parts[0] != "api") return static_file(ctx, r, target);
		if (parts.size() < 2 || parts[1] != "v1") return reply_error(r, 404, "not_found", "no such resource");
		if (!has_token(ctx, r)) return reply_error(r, 401, "unauthorized", "a valid bearer token is required");
		parts.erase(parts.begin(), parts.begin() + 2);
		return route(ctx, r, parts, query);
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

asio::awaitable<void> serve_events(std::shared_ptr<context> ctx, beast::tcp_stream stream, request req)
{
	if (!host_allowed(*ctx, req)) co_return;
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

asio::awaitable<void> serve(std::shared_ptr<context> ctx, tcp::socket socket)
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
		if (websocket::is_upgrade(req) && req.target() == "/api/v1/events")
		{
			co_await serve_events(ctx, std::move(stream), std::move(req));
			co_return;
		}
		response const res = respond(*ctx, req);
		stream.expires_after(60s);
		auto const [write_error, written] = co_await http::async_write(stream, res, tuple_awaitable);
		if (write_error || !res.keep_alive()) break;
	}
	beast::error_code ignored;
	stream.socket().shutdown(tcp::socket::shutdown_send, ignored);
}

asio::awaitable<void> accept(std::shared_ptr<context> ctx, std::shared_ptr<tcp::acceptor> acceptor)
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
		asio::co_spawn(strand, serve(ctx, std::move(socket)), [](std::exception_ptr e) {
			try { if (e) std::rethrow_exception(e); }
			catch (std::exception const& x) { log("error", "connection failed", {{"error", x.what()}}); }
		});
	}
}

} // namespace

tcp::endpoint start_server(asio::io_context& io, engine& e, server_options options)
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
	auto const ctx = std::make_shared<context>(context{e, std::move(options), bound.address().is_loopback()});
	asio::co_spawn(io, accept(ctx, acceptor), asio::detached);
	return bound;
}

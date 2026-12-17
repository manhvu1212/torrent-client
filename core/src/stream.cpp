#include "stream.hpp"

#include <boost/asio/as_tuple.hpp>
#include <boost/asio/post.hpp>
#include <boost/asio/steady_timer.hpp>
#include <boost/asio/use_awaitable.hpp>
#include <boost/asio/write.hpp>
#include <boost/beast/http.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <optional>

namespace asio = boost::asio;
namespace beast = boost::beast;
namespace http = beast::http;
using namespace std::chrono_literals;

namespace {

constexpr auto tuple_awaitable = asio::as_tuple(asio::use_awaitable);
constexpr std::int64_t read_ahead = 32 * 1024 * 1024;

std::optional<std::int64_t> number(std::string_view s)
{
	std::int64_t v = 0;
	auto const [end, ec] = std::from_chars(s.data(), s.data() + s.size(), v);
	if (ec != std::errc{} || end != s.data() + s.size() || v < 0) return std::nullopt;
	return v;
}

// Asks for the pieces that the reader needs next, and takes the request back when the reader leaves or jumps.
class window
{
public:
	window(engine& e, std::int64_t id, int index, int last, int most) : m_engine(e), m_id(id), m_index(index), m_last(last), m_most(most) {}
	~window() { m_engine.forget_pieces(m_id, m_index, m_from, m_to); }
	window(window const&) = delete;
	window& operator=(window const&) = delete;

	void move_to(int piece)
	{
		if (m_to == 0)
		{
			m_engine.begin_reading(m_id, piece);
			m_from = m_to = piece;
		}
		// Starts small: libtorrent spreads the bandwidth over all pieces that are asked for, and the first one must not wait.
		m_length = std::min(m_length * 2, m_most);
		int const to = std::max(m_to, std::min(piece + m_length, m_last + 1));
		if (to > m_to) m_engine.expect_pieces(m_id, m_to, to, piece);
		if (piece > m_from) m_engine.forget_pieces(m_id, m_index, m_from, piece);
		m_from = piece;
		m_to = to;
	}

private:
	engine& m_engine;
	std::int64_t const m_id;
	int const m_index, m_last, m_most;
	int m_length = 1, m_from = 0, m_to = 0;
};

struct arrival
{
	explicit arrival(asio::any_io_executor const& x) : wake(x) {}
	asio::steady_timer wake;
	bool done = false;
	engine::piece_data data;
};

bool hung_up(beast::tcp_stream& stream)
{
	char c;
	boost::system::error_code ec;
	stream.socket().non_blocking(true, ec);
	std::size_t const n = stream.socket().receive(asio::buffer(&c, 1), asio::socket_base::message_peek, ec);
	return ec ? ec != asio::error::would_block && ec != asio::error::try_again : n == 0;
}

// Waits until the piece is there. The result is empty when the reader has left or the torrent cannot deliver.
asio::awaitable<engine::piece_data> next_piece(engine& e, beast::tcp_stream& stream, std::int64_t id, int piece)
{
	auto const a = std::make_shared<arrival>(stream.get_executor());
	e.read_piece(id, piece, [a, x = stream.get_executor()](engine::piece_data data) {
		asio::post(x, [a, data = std::move(data)] {
			a->data = data;
			a->done = true;
			a->wake.cancel();
		});
	});
	for (int round = 1; !a->done; ++round)
	{
		a->wake.expires_after(500ms);
		co_await a->wake.async_wait(tuple_awaitable);
		if (a->done) break;
		if (hung_up(stream)) co_return engine::piece_data{};
		if (round % 6 == 0) e.ask_again(id, piece); // the piece may have failed its check; also notices a removed torrent
	}
	co_return a->data;
}

} // namespace

byte_range parse_range(std::string_view h, std::int64_t const size)
{
	constexpr std::string_view unit = "bytes=";
	byte_range const whole{byte_range::kind::whole, 0, size - 1};
	if (h.substr(0, unit.size()) != unit || h.find(',') != h.npos) return whole;
	h.remove_prefix(unit.size());
	auto const dash = h.find('-');
	if (dash == h.npos) return whole;
	auto const first = number(h.substr(0, dash)), last = number(h.substr(dash + 1));
	byte_range r{byte_range::kind::part, 0, size - 1};
	if (first)
	{
		if (!last && dash + 1 != h.size()) return whole;
		if (last && *last < *first) return whole;
		r.first = *first;
		if (last) r.last = std::min(*last, size - 1);
	}
	else
	{
		if (dash != 0 || !last) return whole;
		if (*last == 0) return {byte_range::kind::unsatisfiable, 0, -1};
		r.first = std::max<std::int64_t>(size - *last, 0);
	}
	if (r.first >= size) return {byte_range::kind::unsatisfiable, 0, -1};
	return r;
}

char const* media_type(std::string_view path)
{
	static constexpr std::array<std::pair<std::string_view, char const*>, 23> types{{
		{"mp4", "video/mp4"}, {"m4v", "video/mp4"}, {"mkv", "video/x-matroska"}, {"webm", "video/webm"}, {"avi", "video/x-msvideo"},
		{"mov", "video/quicktime"}, {"wmv", "video/x-ms-wmv"}, {"flv", "video/x-flv"}, {"mpg", "video/mpeg"}, {"mpeg", "video/mpeg"},
		{"ts", "video/mp2t"}, {"m2ts", "video/mp2t"}, {"ogv", "video/ogg"}, {"mp3", "audio/mpeg"}, {"m4a", "audio/mp4"}, {"aac", "audio/aac"},
		{"flac", "audio/flac"}, {"ogg", "audio/ogg"}, {"opus", "audio/ogg"}, {"wav", "audio/wav"}, {"wma", "audio/x-ms-wma"},
		{"srt", "text/plain; charset=utf-8"}, {"vtt", "text/vtt; charset=utf-8"}}};
	auto const dot = path.rfind('.');
	std::string extension(dot == path.npos ? "" : path.substr(dot + 1));
	for (char& c : extension) c = char(std::tolower(static_cast<unsigned char>(c)));
	for (auto const& [key, type] : types)
		if (key == extension) return type;
	return "application/octet-stream";
}

asio::awaitable<bool> serve_file(engine& e, beast::tcp_stream& stream, http::request<http::string_body> const& request,
	std::int64_t const id, int const index)
{
	bool const head = request.method() == http::verb::head;
	if (!head && request.method() != http::verb::get) throw api_error(405, "method_not_allowed", "this resource does not support this method");
	engine::file_place const file = e.file(id, index);

	// The content of a torrent never changes, so a saved part stays valid.
	std::string_view const condition = request[http::field::if_range];
	byte_range const range = condition.empty() || condition == file.etag ? parse_range(request[http::field::range], file.size)
		: byte_range{byte_range::kind::whole, 0, file.size - 1};
	std::int64_t const length = range.last - range.first + 1;

	http::response<http::empty_body> answer{http::status::ok, request.version()};
	answer.set(http::field::accept_ranges, "bytes");
	answer.set(http::field::content_type, media_type(file.path));
	answer.set(http::field::etag, file.etag);
	answer.set(http::field::cache_control, "no-store");
	answer.set("X-Content-Type-Options", "nosniff");
	answer.set("Content-Security-Policy", "sandbox");
	answer.set("Cross-Origin-Resource-Policy", "same-origin");
	answer.keep_alive(request.keep_alive());
	if (range.type == byte_range::kind::unsatisfiable)
	{
		answer.result(http::status::range_not_satisfiable);
		answer.set(http::field::content_range, "bytes */" + std::to_string(file.size));
	}
	else if (range.type == byte_range::kind::part)
	{
		answer.result(http::status::partial_content);
		answer.set(http::field::content_range,
			"bytes " + std::to_string(range.first) + "-" + std::to_string(range.last) + "/" + std::to_string(file.size));
	}
	answer.content_length(std::uint64_t(range.type == byte_range::kind::unsatisfiable ? 0 : length));

	stream.expires_after(60s);
	http::response_serializer<http::empty_body> serializer(answer);
	if (auto const [ec, n] = co_await http::async_write_header(stream, serializer, tuple_awaitable); ec) co_return false;
	if (head || range.type == byte_range::kind::unsatisfiable || length == 0) co_return request.keep_alive();

	// A player that is paused simply stops reading, for as long as the user likes.
	stream.expires_never();
	boost::system::error_code ignored;
	stream.socket().set_option(asio::socket_base::keep_alive(true), ignored);

	std::int64_t position = file.offset + range.first;
	std::int64_t const end = file.offset + range.last + 1;
	int const ahead = int(std::clamp<std::int64_t>(read_ahead / file.piece_length, 4, 64));
	window wanted(e, id, index, int((end - 1) / file.piece_length), ahead);
	while (position < end)
	{
		int const piece = int(position / file.piece_length);
		wanted.move_to(piece);
		engine::piece_data const data = co_await next_piece(e, stream, id, piece);
		std::int64_t const start = position - std::int64_t(piece) * file.piece_length;
		std::int64_t const n = std::min(data.size - start, end - position);
		if (n <= 0) co_return false; // the header promised more, so the connection must end
		auto const [ec, written] = co_await asio::async_write(stream, asio::buffer(data.bytes.get() + start, std::size_t(n)), tuple_awaitable);
		if (ec) co_return false;
		position += n;
	}
	co_return request.keep_alive();
}

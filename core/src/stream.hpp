#pragma once

#include "engine.hpp"

#include <boost/asio/awaitable.hpp>
#include <boost/beast/core/tcp_stream.hpp>
#include <boost/beast/http/message.hpp>
#include <boost/beast/http/string_body.hpp>

// The part of a file that a Range header asks for. `last` is inclusive.
struct byte_range
{
	enum class kind { whole, part, unsatisfiable };
	kind type = kind::whole;
	std::int64_t first = 0, last = -1;
};

// A header that is malformed or asks for several parts is ignored, as RFC 9110 allows.
byte_range parse_range(std::string_view header, std::int64_t size);

// The MIME type of a media file. Everything else is "application/octet-stream": a torrent must not be able to put a web
// page on the address of the user interface.
char const* media_type(std::string_view path);

// Answers a GET or HEAD request for a file of a torrent, also while it is still downloading: the pieces at the position
// of the reader are fetched first. Returns false when the connection cannot be used any more. Throws api_error before
// anything has been sent.
boost::asio::awaitable<bool> serve_file(engine& e, boost::beast::tcp_stream& stream,
	boost::beast::http::request<boost::beast::http::string_body> const& request, std::int64_t id, int index);

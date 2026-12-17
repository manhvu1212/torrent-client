// Raw bytes on a connection: HTTP, WebSocket and the streaming of files.
// "TOKEN" in the input becomes the access token and "STREAM" the address of a film.

#include "core.hpp"

namespace {

struct server : fuzz_core
{
	tcp::endpoint where;
	std::string film;
	std::thread thread;

	server()
	{
		maker->start({{"path", (root / "src" / "film.mkv").string()}, {"seed", true}});
		for (int i = 0; i < 200 && core->list().empty(); ++i) std::this_thread::sleep_for(50ms);
		if (core->list().empty()) fail("there is no film", json::serialize(maker->status()));
		std::int64_t const id = core->list()[0].as_object().at("id").as_int64();
		film = "/stream/" + stream_key(*ctx, id, 0) + "/" + std::to_string(id) + "/0/film.mkv";
		auto const acceptor = std::make_shared<tcp::acceptor>(io, tcp::endpoint(asio::ip::address_v4::loopback(), 0));
		where = acceptor->local_endpoint();
		asio::co_spawn(io, accept(ctx, acceptor, entrance::network), asio::detached);
		thread = std::thread([this] { io.run(); });
	}
};

void replace_all(std::string& s, std::string_view what, std::string_view with)
{
	for (auto at = s.find(what); at != s.npos; at = s.find(what, at + with.size())) s.replace(at, what.size(), with);
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(std::uint8_t const* data, std::size_t size)
{
	static server& s = *new server;
	std::string input(reinterpret_cast<char const*>(data), size);
	replace_all(input, "TOKEN", fuzz_core::token);
	replace_all(input, "STREAM", s.film);

	asio::io_context io;
	tcp::socket socket(io);
	boost::system::error_code ec;
	socket.connect(s.where, ec);
	if (ec) return 0;
	socket.set_option(asio::socket_base::linger(true, 0), ec); // no waiting state, or the ports run out
	asio::write(socket, asio::buffer(input), ec);
	socket.shutdown(tcp::socket::shutdown_send, ec);
	std::string answer;
	char buffer[8192];
	while (answer.size() < 200000)
	{
		std::size_t const n = socket.read_some(asio::buffer(buffer), ec);
		if (ec) break;
		answer.append(buffer, n);
	}
	if (answer.find("\"code\":\"internal\"") != std::string::npos) fuzz_core::fail("internal error", answer);
	// Removing the film is the only thing that cannot be taken back.
	if (s.core->list().empty()) std::exit(0);
	return 0;
}

#include "fetch.hpp"
#include "common.hpp"

#include <curl/curl.h>
#ifdef _WIN32
#include <ws2tcpip.h>
#endif

#include <algorithm>
#include <memory>

namespace {

constexpr std::size_t max_size = 32 * 1024 * 1024;

std::size_t receive(char* data, std::size_t, std::size_t n, void* user)
{
	auto& body = *static_cast<std::string*>(user);
	if (body.size() + n > max_size) return 0; // makes curl stop with an error
	body.append(data, n);
	return n;
}

int progress(void* user, curl_off_t, curl_off_t, curl_off_t, curl_off_t)
{
	return static_cast<std::atomic<bool> const*>(user)->load() ? 1 : 0; // called at least once per second; 1 ends the transfer
}

bool starts_with(std::string s, std::string_view prefix)
{
	s.resize(std::min(s.size(), prefix.size()));
	std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return char(std::tolower(c)); });
	return s == prefix;
}

#ifdef _WIN32
// curl cannot bind to an adapter on Windows. Binding to its address would not be enough: Windows may still send through another one.
int bind_adapter(void* user, curl_socket_t s, curlsocktype)
{
	auto const& o = *static_cast<fetch_options const*>(user);
	WSAPROTOCOL_INFOW info{};
	int size = sizeof(info);
	if (getsockopt(s, SOL_SOCKET, SO_PROTOCOL_INFOW, reinterpret_cast<char*>(&info), &size) != 0) return CURL_SOCKOPT_ERROR;
	bool const v6 = info.iAddressFamily == AF_INET6;
	DWORD const index = v6 ? o.index_v6 : htonl(o.index_v4); // in network byte order for IPv4 only
	if (index == 0) return CURL_SOCKOPT_ERROR; // would mean "any adapter"
	return setsockopt(s, v6 ? IPPROTO_IPV6 : IPPROTO_IP, v6 ? IPV6_UNICAST_IF : IP_UNICAST_IF, reinterpret_cast<char const*>(&index), sizeof(index)) == 0
		? CURL_SOCKOPT_OK : CURL_SOCKOPT_ERROR;
}
#endif

using handle = std::unique_ptr<CURL, decltype(&curl_easy_cleanup)>;

handle prepare(std::string const& url, fetch_options const& options, std::string& body)
{
	static CURLcode const global = curl_global_init(CURL_GLOBAL_DEFAULT);
	if (global != CURLE_OK) throw std::runtime_error("curl does not start");
	handle curl(curl_easy_init(), curl_easy_cleanup);
	if (!curl) throw std::runtime_error("curl does not start");
	CURL* const c = curl.get();
	curl_easy_setopt(c, CURLOPT_URL, url.c_str());
	curl_easy_setopt(c, CURLOPT_PROTOCOLS_STR, "http,https");
	curl_easy_setopt(c, CURLOPT_USERAGENT, (std::string("torrent-client/") + app_version).c_str());
	curl_easy_setopt(c, CURLOPT_ACCEPT_ENCODING, "");
	curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT, 15L);
	curl_easy_setopt(c, CURLOPT_TIMEOUT, 60L);
	curl_easy_setopt(c, CURLOPT_NOSIGNAL, 1L);
	curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, receive);
	curl_easy_setopt(c, CURLOPT_WRITEDATA, &body);
	if (options.cancelled)
	{
		curl_easy_setopt(c, CURLOPT_XFERINFOFUNCTION, progress);
		curl_easy_setopt(c, CURLOPT_XFERINFODATA, const_cast<std::atomic<bool>*>(options.cancelled));
		curl_easy_setopt(c, CURLOPT_NOPROGRESS, 0L);
	}
	// Always set: without it curl would take a proxy from the environment.
	curl_easy_setopt(c, CURLOPT_PROXY, options.proxy.c_str());
	if (!options.proxy_username.empty())
	{
		curl_easy_setopt(c, CURLOPT_PROXYUSERNAME, options.proxy_username.c_str());
		curl_easy_setopt(c, CURLOPT_PROXYPASSWORD, options.proxy_password.c_str());
	}
	if (!options.local_address.empty()) curl_easy_setopt(c, CURLOPT_INTERFACE, ("host!" + options.local_address).c_str());

	if (!options.device.empty())
	{
#ifdef _WIN32
		curl_easy_setopt(c, CURLOPT_SOCKOPTFUNCTION, bind_adapter);
		curl_easy_setopt(c, CURLOPT_SOCKOPTDATA, const_cast<fetch_options*>(&options));
#else
		curl_easy_setopt(c, CURLOPT_INTERFACE, ("if!" + options.device).c_str());
#endif
	}
	return curl;
}

void perform(CURL* c)
{
	char error[CURL_ERROR_SIZE] = "";
	curl_easy_setopt(c, CURLOPT_ERRORBUFFER, error);
	CURLcode const r = curl_easy_perform(c);
	curl_easy_setopt(c, CURLOPT_ERRORBUFFER, nullptr);
	if (r == CURLE_WRITE_ERROR) throw api_error(502, "fetch_failed", "the answer is too large");
	if (r == CURLE_URL_MALFORMAT) throw api_error(400, "invalid_url", "this is not a valid address");
	if (r != CURLE_OK) throw api_error(502, "fetch_failed", *error ? error : curl_easy_strerror(r));
}

} // namespace

fetched fetch(std::string const& address, fetch_options const& options)
{
	std::string url = address;
	// Redirects are followed by hand: some sites lead to a magnet link, which curl does not know.
	for (int redirects = 0; redirects < 6; ++redirects)
	{
		if (starts_with(url, "magnet:")) return {{}, url};
		if (!starts_with(url, "http://") && !starts_with(url, "https://"))
			throw api_error(400, "invalid_url", "only http, https and magnet addresses are possible");

		fetched result;
		handle const curl = prepare(url, options, result.body);
		CURL* const c = curl.get();
		perform(c);
		long status = 0;
		curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &status);
		char* next = nullptr;
		curl_easy_getinfo(c, CURLINFO_REDIRECT_URL, &next);
		if (status >= 300 && status < 400 && next)
		{
			url = next;
			continue;
		}
		if (status != 200) throw api_error(502, "fetch_failed", "the server answered with status " + std::to_string(status));
		return result;
	}
	throw api_error(502, "fetch_failed", "too many redirects");
}

void post_json(std::string const& url, std::string const& body, fetch_options const& options)
{
	std::string answer;
	handle const curl = prepare(url, options, answer);
	CURL* const c = curl.get();
	std::unique_ptr<curl_slist, decltype(&curl_slist_free_all)> const headers(curl_slist_append(nullptr, "Content-Type: application/json"), curl_slist_free_all);
	curl_easy_setopt(c, CURLOPT_HTTPHEADER, headers.get());
	curl_easy_setopt(c, CURLOPT_POSTFIELDSIZE_LARGE, curl_off_t(body.size()));
	curl_easy_setopt(c, CURLOPT_POSTFIELDS, body.c_str());
	perform(c);
	long status = 0;
	curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &status);
	if (status < 200 || status > 299) throw api_error(502, "fetch_failed", "the server answered with status " + std::to_string(status));
}

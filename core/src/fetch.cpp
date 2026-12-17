#include "fetch.hpp"
#include "common.hpp"

#include <curl/curl.h>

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

bool starts_with(std::string s, std::string_view prefix)
{
	s.resize(std::min(s.size(), prefix.size()));
	std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return char(std::tolower(c)); });
	return s == prefix;
}

} // namespace

fetched fetch(std::string const& address, fetch_options const& options)
{
	static CURLcode const global = curl_global_init(CURL_GLOBAL_DEFAULT);
	if (global != CURLE_OK) throw std::runtime_error("curl does not start");

	std::string url = address;
	// Redirects are followed by hand: some sites lead to a magnet link, which curl does not know.
	for (int redirects = 0; redirects < 6; ++redirects)
	{
		if (starts_with(url, "magnet:")) return {{}, url};
		if (!starts_with(url, "http://") && !starts_with(url, "https://"))
			throw api_error(400, "invalid_url", "only http, https and magnet addresses are possible");

		std::unique_ptr<CURL, decltype(&curl_easy_cleanup)> const curl(curl_easy_init(), curl_easy_cleanup);
		if (!curl) throw std::runtime_error("curl does not start");
		CURL* const c = curl.get();
		fetched result;
		char error[CURL_ERROR_SIZE] = "";
		curl_easy_setopt(c, CURLOPT_URL, url.c_str());
		curl_easy_setopt(c, CURLOPT_PROTOCOLS_STR, "http,https");
		curl_easy_setopt(c, CURLOPT_USERAGENT, (std::string("torrent-client/") + app_version).c_str());
		curl_easy_setopt(c, CURLOPT_ACCEPT_ENCODING, "");
		curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT, 15L);
		curl_easy_setopt(c, CURLOPT_TIMEOUT, 60L);
		curl_easy_setopt(c, CURLOPT_NOSIGNAL, 1L);
		curl_easy_setopt(c, CURLOPT_ERRORBUFFER, error);
		curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, receive);
		curl_easy_setopt(c, CURLOPT_WRITEDATA, &result.body);
		// Always set: without it curl would take a proxy from the environment.
		curl_easy_setopt(c, CURLOPT_PROXY, options.proxy.c_str());
		if (!options.proxy_username.empty())
		{
			curl_easy_setopt(c, CURLOPT_PROXYUSERNAME, options.proxy_username.c_str());
			curl_easy_setopt(c, CURLOPT_PROXYPASSWORD, options.proxy_password.c_str());
		}
		if (!options.local_address.empty()) curl_easy_setopt(c, CURLOPT_INTERFACE, ("host!" + options.local_address).c_str());

		CURLcode const r = curl_easy_perform(c);
		if (r == CURLE_WRITE_ERROR) throw api_error(502, "fetch_failed", "the answer is too large");
		if (r == CURLE_URL_MALFORMAT) throw api_error(400, "invalid_url", "this is not a valid address");
		if (r != CURLE_OK) throw api_error(502, "fetch_failed", *error ? error : curl_easy_strerror(r));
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

#include "request.hpp"

#include <algorithm>
#include <filesystem>

std::string valid_utf8(std::string_view const in)
{
	std::string out;
	out.reserve(in.size());
	for (std::size_t i = 0; i < in.size();)
	{
		auto const byte = [&](std::size_t k) { return i + k < in.size() ? static_cast<unsigned char>(in[i + k]) : 0u; };
		unsigned const a = byte(0), b = byte(1);
		// The second byte is restricted where a shorter form, a surrogate or a value above U+10FFFF would be possible.
		std::size_t length = a < 0x80 ? 1 : a >= 0xc2 && a <= 0xdf ? 2 : a >= 0xe0 && a <= 0xef ? 3 : a >= 0xf0 && a <= 0xf4 ? 4 : 0;
		if (length > 1 && (b < (a == 0xe0 ? 0xa0u : a == 0xf0 ? 0x90u : 0x80u) || b > (a == 0xed ? 0x9fu : a == 0xf4 ? 0x8fu : 0xbfu))) length = 0;
		for (std::size_t k = 2; k < length; ++k)
			if (byte(k) < 0x80 || byte(k) > 0xbf) { length = 0; break; }
		if (length) out.append(in.substr(i, length));
		else out += "\xef\xbf\xbd";
		i += length ? length : 1;
	}
	return out;
}

std::string to_text(json::value const& v) { return valid_utf8(json::serialize(v)); }

std::string decode_base64(std::string_view in)
{
	std::string out;
	out.reserve(in.size() * 3 / 4);
	std::uint32_t bits = 0;
	int n = 0;
	while (!in.empty() && in.back() == '=') in.remove_suffix(1);
	for (char const c : in)
	{
		int const v = c >= 'A' && c <= 'Z' ? c - 'A' : c >= 'a' && c <= 'z' ? c - 'a' + 26
			: c >= '0' && c <= '9' ? c - '0' + 52 : c == '+' ? 62 : c == '/' ? 63 : -1;
		if (v < 0) throw api_error(400, "invalid_torrent", "\"torrent\" is not valid base64");
		bits = (bits << 6) | std::uint32_t(v);
		n += 6;
		if (n >= 8)
		{
			n -= 8;
			out.push_back(char((bits >> n) & 0xff));
		}
	}
	return out;
}

std::string encode_base64(std::string const& in)
{
	static char const digits[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
	std::string out;
	for (std::size_t i = 0; i < in.size(); i += 3)
	{
		std::uint32_t v = 0;
		for (std::size_t k = 0; k < 3; ++k) v = (v << 8) | (i + k < in.size() ? static_cast<unsigned char>(in[i + k]) : 0u);
		for (std::size_t k = 0; k < 4; ++k) out.push_back(i + k <= in.size() ? digits[(v >> (18 - 6 * k)) & 63] : '=');
	}
	return out;
}

std::string text(json::object const& o, char const* key)
{
	if (!o.at(key).is_string()) throw api_error(400, "invalid_request", std::string(key) + " must be a string");
	return std::string(o.at(key).get_string());
}

bool boolean(json::object const& o, char const* key)
{
	if (!o.at(key).is_bool()) throw api_error(400, "invalid_request", std::string(key) + " must be true or false");
	return o.at(key).get_bool();
}

int integer(json::value const& v, char const* key, std::int64_t low, std::int64_t high)
{
	if (!v.is_int64() || v.get_int64() < low || v.get_int64() > high)
		throw api_error(400, "invalid_request", std::string(key) + " must be an integer from "
			+ std::to_string(low) + " to " + std::to_string(high));
	return int(v.get_int64());
}

void only_keys(json::object const& o, std::initializer_list<std::string_view> allowed)
{
	for (auto const& kv : o)
		if (std::find(allowed.begin(), allowed.end(), std::string_view(kv.key())) == allowed.end())
			throw api_error(400, "invalid_request", "unknown field: " + std::string(kv.key()));
}

std::string absolute_path(json::object const& o, char const* key)
{
	std::string const p = text(o, key);
	if (!std::filesystem::path(p).is_absolute())
		throw api_error(400, "invalid_request", std::string(key) + " must be an absolute path");
	return p;
}

#pragma once

#include <glib.h>
#include <cstring>
#include <string>
#include <string_view>

// Share the same validation in the manager and the standalone web process.
namespace web::custom {

inline size_t members(const std::string &data) {
    bool quoted = false;
    size_t count = 0;
    for (size_t i = 0; i < data.size(); ++i) {
        if (quoted && data[i] == '\\') ++i;
        else if (data[i] == '"') quoted = !quoted;
        else if (!quoted && data[i] == ':') ++count;
    }
    return count;
}

// Refuse to store credentials. GUri decodes percent
// escapes before this check, including keys inside fragment-based routes.
inline bool sensitive(const char *part) {
    if (!part) return false;
    std::string_view rest(part);
    while (!rest.empty()) {
        const size_t next = rest.find_first_of("&;?#");
        const auto pair = rest.substr(0, next);
        const auto key = pair.substr(0, pair.find('='));
        for (std::string_view name : {"password", "passwd", "token", "access_token", "refresh_token",
                "id_token", "auth", "authorization", "apikey", "api_key", "api-key", "x-plex-token",
                "client_secret", "signature", "sig"})
            if (key.size() == name.size() && !g_ascii_strncasecmp(key.data(), name.data(), key.size()))
                return true;
        if (next == std::string_view::npos) break;
        rest.remove_prefix(next + 1);
    }
    return false;
}

inline bool validUrl(const std::string &url) {
    if (url.empty() || url.size() > 8190) return false;
    for (unsigned char c : url)
        if (c <= ' ' || c >= 127 || strchr("\\<>\"{}|^", c)) return false;
    const auto start = url.find("://");
    if (start == std::string::npos) return false;
    const auto tail = std::string_view(url).substr(start + 3);
    const auto authority = tail.substr(0, tail.find_first_of("/?#"));
    if (authority.empty() || authority.back() == ':' || authority.find_first_of("%@") != std::string_view::npos)
        return false;
    g_autoptr(GUri) parsed = g_uri_parse(url.c_str(), G_URI_FLAGS_NONE, nullptr);
    if (!parsed || (g_strcmp0(g_uri_get_scheme(parsed), "https") && g_strcmp0(g_uri_get_scheme(parsed), "http"))
        || g_uri_get_userinfo(parsed) || g_uri_get_port(parsed) == 0) return false;
    const char *host = g_uri_get_host(parsed);
    if (!host || !*host) return false;
    if (!g_hostname_is_ip_address(host)) {
        const std::string_view domain(host);
        if (domain.size() > 254 || domain.back() == '-'
            || domain.find_first_not_of("0123456789.") == std::string_view::npos) return false;
        size_t len = 0;
        for (const char *p = host; *p; ++p) {
            if (*p == '.') {
                if (!len || p[-1] == '-') return false;
                len = 0;
            } else {
                if (!(g_ascii_isalnum(*p) || *p == '_' || (*p == '-' && len))) return false;
                if (++len > 63) return false;
            }
        }
    }
    for (const char *part : {g_uri_get_path(parsed), g_uri_get_query(parsed), g_uri_get_fragment(parsed)})
        for (const char *p = part; p && *p; ++p)
            if (g_ascii_iscntrl(*p)) return false;
    return !sensitive(g_uri_get_query(parsed)) && !sensitive(g_uri_get_fragment(parsed));
}

// Match QString's UTF-16 code unit count.
inline bool validName(const std::string &name) {
    if (name.find('\0') != std::string::npos || !g_utf8_validate(name.data(), name.size(), nullptr)) return false;
    unsigned units = 0;
    bool visible = false;
    for (const char *p = name.c_str(); *p; p = g_utf8_next_char(p)) {
        const auto ch = g_utf8_get_char(p);
        // Names also appear in desktop menus and terminal listings. Keep
        // natural RTL scripts and emoji, reject explicit direction overrides.
        if (g_unichar_iscntrl(ch) || (ch >= 0x2028 && ch <= 0x202e)
            || (ch >= 0x2066 && ch <= 0x2069) || ch == 0xfffe || ch == 0xffff) return false;
        if (g_unichar_isspace(ch) && (!units || !*g_utf8_next_char(p))) return false;
        if (g_unichar_isgraph(ch) && g_unichar_type(ch) != G_UNICODE_FORMAT) visible = true;
        units += ch > 0xffff ? 2 : 1;
        if (units > 96) return false;
    }
    return visible;
}

} // namespace web::custom

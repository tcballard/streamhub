#pragma once

#include "profile_owner.h"
#include "custom_site.h"
#include <glib/gstdio.h>
#include <json-c/json.h>
#include <memory>

namespace web::custom {

// QStandardPaths::GenericConfigLocation on Linux. Open each component
// relative to the previous descriptor; never follow a settings-file link
// or block on a pipe. The Hub saves this file privately with QSaveFile.
inline std::string settings() {
    const auto *base = g_get_user_config_dir();
    if (!base || !g_path_is_absolute(base)) return {};
    auto safeDirectory = [](int fd) {
        struct stat st{};
        return fd >= 0 && !fstat(fd, &st) && S_ISDIR(st.st_mode)
            && st.st_uid == geteuid() && !(st.st_mode & 0022);
    };
    constexpr int flags = O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK;
    g_autofd int config = open(base, flags | O_DIRECTORY);
    if (!safeDirectory(config)) return {};
    g_autofd int stream = openat(config, "stream", flags | O_DIRECTORY);
    if (!safeDirectory(stream)) return {};
    g_autofd int file = openat(stream, "services.json", flags);
    struct stat st{};
    if (file < 0 || fstat(file, &st) || !S_ISREG(st.st_mode) || st.st_uid != geteuid()
        || (st.st_mode & 0077) || st.st_nlink != 1 || st.st_size <= 0 || st.st_size > 1024 * 1024)
        return {};
    std::string data(st.st_size, '\0');
    for (size_t pos = 0; pos < data.size();) {
        const auto n = read(file, data.data() + pos, data.size() - pos);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return {};
        pos += size_t(n);
    }
    char extra;
    if (read(file, &extra, 1) || data.find('\0') != std::string::npos) return {};
    return data;
}

// json-c normally keeps just the last value of a repeated key. Detect
// discarded members (including escaped spellings) in the validated JSON.
inline size_t members(json_object *value) {
    size_t count = 0;
    if (json_object_is_type(value, json_type_object)) {
        json_object_iter field;
        json_object_object_foreachC(value, field) count += 1 + members(field.val);
    } else if (json_object_is_type(value, json_type_array)) {
        for (size_t i = 0; i < json_object_array_length(value); ++i)
            count += members(json_object_array_get_idx(value, i));
    }
    return count;
}

inline std::string field(json_object *object, const char *key) {
    auto *value = json_object_object_get(object, key);
    if (!json_object_is_type(value, json_type_string)) return {};
    std::string text(json_object_get_string(value), json_object_get_string_len(value));
    if (!g_utf8_validate(text.data(), text.size(), nullptr)) return {};
    return text;
}

inline bool resolve(std::string_view id, std::string &title, std::string &url) {
    if (!customId(id)) return false;
    const auto data = settings();
    if (data.empty() || data.find("\\u0000") != std::string::npos) return false;
    std::unique_ptr<json_tokener, decltype(&json_tokener_free)> parser(json_tokener_new_ex(24), json_tokener_free);
    if (!parser) return false;
    json_tokener_set_flags(parser.get(), JSON_TOKENER_STRICT | JSON_TOKENER_VALIDATE_UTF8);
    std::unique_ptr<json_object, decltype(&json_object_put)> root(
        json_tokener_parse_ex(parser.get(), data.data(), static_cast<int>(data.size())), json_object_put);
    if (json_tokener_get_error(parser.get()) != json_tokener_success
        || json_tokener_get_parse_end(parser.get()) != data.size()
        || !json_object_is_type(root.get(), json_type_object) || members(root.get()) != members(data))
        return false;
    auto *list = json_object_object_get(root.get(), "custom");
    if (!json_object_is_type(list, json_type_array)) return false;
    json_object *match = nullptr;
    for (size_t i = 0; i < json_object_array_length(list); ++i) {
        auto *entry = json_object_array_get_idx(list, i);
        if (!json_object_is_type(entry, json_type_object) || field(entry, "id") != id) continue;
        if (match) return false; // Ambiguous even if only one copy is enabled.
        match = entry;
    }
    if (!match) return false;
    auto *enabled = json_object_object_get(match, "enabled");
    if (!json_object_is_type(enabled, json_type_boolean) || !json_object_get_boolean(enabled)) return false;
    const auto name = field(match, "name");
    const auto endpoint = field(match, "url");
    if (!validName(name) || !validUrl(endpoint)) return false;
    title = name;
    url = endpoint;
    return true;
}

} // namespace web::custom

// Accept only an ID, never a caller-supplied address. Re-reading the same
// private settings as WPE prevents a stale icon from raising an old page.
inline bool web::ProfileOwner::activateSaved(const char *profile, const char *runtimeRoot, const char *id,
                                             const std::string &token) {
    std::string title, url;
    if (!id || !custom::resolve(id, title, url)) return false;
    const Site saved{id, url.c_str(), title.c_str()};
    return activateMatch(profile, runtimeRoot, &saved, token);
}

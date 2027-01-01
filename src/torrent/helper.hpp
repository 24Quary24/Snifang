// What the two halves of the torrent helper share.
#pragma once

#include <libtorrent/session.hpp>

#include <map>
#include <string>
#include <vector>

/// One line of JSON.
class Json {
public:
    Json() = default;
    explicit Json(char const* event) { str("e", event); }
    Json& str(char const* key, std::string const& value);
    Json& num(char const* key, std::int64_t value) { return raw(key, std::to_string(value)); }
    Json& flag(char const* key, bool value) { return raw(key, value ? "true" : "false"); }
    Json& raw(char const* key, std::string const& value);
    std::string text() const { return "{" + body + "}"; }
private:
    std::string body;
};
void say(Json const& j);

std::vector<std::string> split(std::string const& text, char by);
/// Undoes percent-encoding.
std::string decode(std::string const& text);
std::int64_t number(std::string const& text);

// Files. Paths are UTF-8.
std::vector<char> read_file(std::string const& path);
bool write_file(std::string const& path, std::vector<char> const& data);
void remove_file(std::string const& path);
/// Whether this marker was left by a run that the computer itself ended, by a crash or power cut.
bool cut_off(std::string const& marker);
void mark_downloaded(std::string const& path);

// The connection to the network.
lt::session& ses();
void open_session(std::string const& state_dir);
void close_session(std::string const& state_dir);
void configure(std::map<std::string, std::string> const& s);
/// Stops everything while the chosen network adapter is missing.
void watch_network();

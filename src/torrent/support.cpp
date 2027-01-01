// The network settings, and small things for text and files.
#include "helper.hpp"

#include <libtorrent/alert.hpp>
#include <libtorrent/ip_filter.hpp>
#include <libtorrent/mmap_disk_io.hpp>
#include <libtorrent/session_params.hpp>
#include <libtorrent/settings_pack.hpp>

#ifdef _WIN32
#include <winsock2.h>
#include <iphlpapi.h>
#include <winhttp.h>
#else
#include <ifaddrs.h>
#include <net/if.h>
#include <sys/stat.h>
#include <unistd.h>
#include <climits>
#endif

#include <chrono>
#include <cstdio>
#include <memory>

using lt::settings_pack;

namespace {

std::unique_ptr<lt::session> session;
std::map<std::string, std::string> wanted;
std::string bound; // the adapter in use, as Windows' own name for it
bool waiting = false;

#ifdef _WIN32
std::wstring wide(std::string const& s) {
    int const n = MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), nullptr, 0);
    std::wstring out(size_t(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), out.data(), n);
    return out;
}

/// A path that may be longer than Windows' usual limit.
std::wstring long_path(std::string const& s) {
    auto out = wide(s);
    for (auto& c : out) if (c == L'/') c = L'\\';
    return out.size() > 2 && out[1] == L':' ? L"\\\\?\\" + out : out;
}

std::string narrow(wchar_t const* s) {
    int const n = WideCharToMultiByte(CP_UTF8, 0, s, -1, nullptr, 0, nullptr, nullptr);
    std::string out(size_t(n > 0 ? n - 1 : 0), '\0');
    if (n > 1) WideCharToMultiByte(CP_UTF8, 0, s, -1, out.data(), n, nullptr, nullptr);
    return out;
}

/// Anything that is not proper text becomes a question mark.
std::string proper(std::string const& s) { return narrow(wide(s).c_str()); }

FILE* open_file(std::string const& path, bool write) { return _wfopen(long_path(path).c_str(), write ? L"wb" : L"rb"); }

/// "{GUID}" of a connected adapter, by the name Windows shows, or "" when it is not there.
std::string adapter(std::string const& name) {
    ULONG size = 32768;
    std::vector<char> room;
    auto* list = static_cast<IP_ADAPTER_ADDRESSES*>(nullptr);
    for (int i = 0; i < 3; ++i) {
        room.resize(size);
        list = reinterpret_cast<IP_ADAPTER_ADDRESSES*>(room.data());
        ULONG const r = GetAdaptersAddresses(AF_UNSPEC, GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_DNS_SERVER, nullptr, list, &size);
        if (r == NO_ERROR) break;
        if (r != ERROR_BUFFER_OVERFLOW) return "";
        list = nullptr;
    }
    auto const look = wide(name);
    for (; list; list = list->Next)
        if (list->OperStatus == IfOperStatusUp && list->FirstUnicastAddress && _wcsicmp(list->FriendlyName, look.c_str()) == 0) return list->AdapterName;
    return "";
}

/// The proxy set by hand in Windows, as "host:port".
std::string system_proxy() {
    WINHTTP_CURRENT_USER_IE_PROXY_CONFIG c = {};
    if (!WinHttpGetIEProxyConfigForCurrentUser(&c)) return "";
    std::string out = c.lpszProxy ? narrow(c.lpszProxy) : "";
    for (auto* p : {c.lpszAutoConfigUrl, c.lpszProxy, c.lpszProxyBypass}) if (p) GlobalFree(p);
    // Either one for everything, or a list such as "http=a:1;https=b:2".
    if (out.find('=') != std::string::npos) {
        std::string best;
        for (auto const& part : split(out, ';')) {
            if (part.rfind("https=", 0) == 0) best = part.substr(6);
            else if (best.empty() && part.rfind("http=", 0) == 0) best = part.substr(5);
        }
        out = best;
    }
    if (auto const at = out.find("://"); at != std::string::npos) out = out.substr(at + 3);
    return out;
}
#else
std::string proper(std::string const& s) {
    std::string out;
    for (size_t i = 0; i < s.size();) {
        unsigned char const c = static_cast<unsigned char>(s[i]);
        size_t const n = c < 0x80 ? 1 : c >= 0xC2 && c < 0xE0 ? 2 : c >= 0xE0 && c < 0xF0 ? 3 : c >= 0xF0 && c < 0xF5 ? 4 : 0;
        bool ok = n > 0 && i + n <= s.size();
        for (size_t k = 1; ok && k < n; ++k) ok = (static_cast<unsigned char>(s[i + k]) & 0xC0) == 0x80;
        if (ok && n > 2) {
            auto const next = static_cast<unsigned char>(s[i + 1]);
            ok = !(c == 0xE0 && next < 0xA0) && !(c == 0xED && next >= 0xA0) && !(c == 0xF0 && next < 0x90) && !(c == 0xF4 && next >= 0x90);
        }
        if (ok) out.append(s, i, n); else out += '?';
        i += ok ? n : 1;
    }
    return out;
}

FILE* open_file(std::string const& path, bool write) { return std::fopen(path.c_str(), write ? "wbe" : "rbe"); }

/// The name of a connected adapter again, or "" when it is not there.
std::string adapter(std::string const& name) {
    ifaddrs* all = nullptr;
    if (getifaddrs(&all) != 0) return "";
    bool found = false;
    for (auto* a = all; a; a = a->ifa_next)
        found = found || (a->ifa_addr && (a->ifa_addr->sa_family == AF_INET || a->ifa_addr->sa_family == AF_INET6) && (a->ifa_flags & IFF_UP) && name == a->ifa_name);
    freeifaddrs(all);
    return found ? name : "";
}

/// The HTTP proxy of the session, as "host:port". Programs on Linux find it in these variables.
std::string system_proxy() {
    for (auto* name : {"https_proxy", "HTTPS_PROXY", "http_proxy"}) {
        char const* const set = std::getenv(name);
        std::string out = set ? set : "";
        if (out.empty()) continue;
        if (auto const at = out.find("://"); at != std::string::npos) out = out.substr(at + 3);
        return out.substr(0, out.find('/'));
    }
    return "";
}
#endif

std::string get(char const* key) {
    auto const at = wanted.find(key);
    return at == wanted.end() ? "" : at->second;
}
bool on(char const* key) { return get(key) == "1"; }

void apply() {
    settings_pack p;
    bool const local = on("local"); // for tests: this computer only
    // Without the chosen adapter nothing may be opened, as that would show the address of another one.
    bool const missing = !get("adapter").empty() && bound.empty();
    p.set_int(settings_pack::download_rate_limit, int(std::min<std::int64_t>(number(get("down")) * 1024, INT_MAX)));
    p.set_int(settings_pack::upload_rate_limit, int(std::min<std::int64_t>(number(get("up")) * 1024, INT_MAX)));
    p.set_int(settings_pack::connections_limit, int(number(get("peers"))));
    p.set_bool(settings_pack::anonymous_mode, on("hide"));
    auto const enc = get("encryption");
    auto const policy = enc == "only" ? settings_pack::pe_forced : enc == "off" ? settings_pack::pe_disabled : settings_pack::pe_enabled;
    p.set_int(settings_pack::out_enc_policy, policy);
    p.set_int(settings_pack::in_enc_policy, policy);
    p.set_int(settings_pack::allowed_enc_level, enc == "only" ? settings_pack::pe_rc4 : settings_pack::pe_both);
    p.set_bool(settings_pack::allow_multiple_connections_per_ip, local);

    // The proxy carries everything or nothing. UDP goes through SOCKS5 or is dropped.
    auto const mode = get("proxy");
    std::string host = get("host");
    int port = int(number(get("host_port"))), type = settings_pack::none;
    bool const named = !get("user").empty();
    if (mode == "http") type = named ? settings_pack::http_pw : settings_pack::http;
    if (mode == "socks") type = named ? settings_pack::socks5_pw : settings_pack::socks5;
    if (mode == "windows" && !local) {
        auto const found = system_proxy();
        if (auto const at = found.rfind(':'); at != std::string::npos) {
            host = found.substr(0, at);
            port = int(number(found.substr(at + 1)));
            type = settings_pack::http;
        }
    }
    bool const proxied = type != settings_pack::none;
    p.set_int(settings_pack::proxy_type, type);
    p.set_str(settings_pack::proxy_hostname, proxied ? host : "");
    p.set_int(settings_pack::proxy_port, proxied ? port : 0);
    p.set_str(settings_pack::proxy_username, mode == "windows" ? "" : get("user"));
    p.set_str(settings_pack::proxy_password, mode == "windows" ? "" : get("pass"));
    p.set_bool(settings_pack::proxy_hostnames, true);
    p.set_bool(settings_pack::proxy_peer_connections, true);
    p.set_bool(settings_pack::proxy_tracker_connections, true);

    bool const udp = (type == settings_pack::none || mode == "socks") && !missing;
    p.set_bool(settings_pack::enable_dht, on("dht") && udp && !local);
    p.set_bool(settings_pack::enable_lsd, on("lsd") && !proxied && !local && !missing);
    p.set_bool(settings_pack::enable_upnp, on("upnp") && !proxied && !local && !missing);
    p.set_bool(settings_pack::enable_natpmp, on("upnp") && !proxied && !local && !missing);
    p.set_bool(settings_pack::enable_outgoing_utp, udp);
    p.set_bool(settings_pack::enable_incoming_utp, udp);

    auto const at = ":" + std::to_string(number(get("port")));
    p.set_str(settings_pack::listen_interfaces, missing ? "" : local ? "127.0.0.1" + at : !bound.empty() ? bound + at : "0.0.0.0" + at + ",[::]" + at);
    p.set_str(settings_pack::outgoing_interfaces, missing ? "{missing}" : bound);
    session->apply_settings(p);
    // Speed limits leave the local network alone. Tests need them there too.
    if (local) {
        lt::ip_filter every;
        every.add_rule(lt::make_address("0.0.0.0"), lt::make_address("255.255.255.255"), 1u << static_cast<std::uint32_t>(lt::session::global_peer_class_id));
        session->set_peer_class_filter(every);
    }
}

} // namespace

lt::session& ses() { return *session; }

void open_session(std::string const& state_dir) {
    lt::session_params params;
    auto const before = read_file(state_dir + "/network.dat");
    if (!before.empty()) params = lt::read_session_params(before, lt::session_handle::save_dht_state);
    params.disk_io_constructor = lt::mmap_disk_io_constructor;
    settings_pack& p = params.settings;
    // Nothing is opened before the first `set` says how.
    p.set_str(settings_pack::listen_interfaces, "");
    p.set_bool(settings_pack::enable_dht, false);
    p.set_bool(settings_pack::enable_lsd, false);
    p.set_bool(settings_pack::enable_upnp, false);
    p.set_bool(settings_pack::enable_natpmp, false);
    p.set_str(settings_pack::user_agent, "Snifang libtorrent/" LIBTORRENT_VERSION);
    p.set_int(settings_pack::alert_mask, lt::alert_category::error | lt::alert_category::storage | lt::alert_category::status);
    p.set_int(settings_pack::stop_tracker_timeout, 2);
    // Otherwise a low upload limit also holds back the requests and receipts of a fast download.
    p.set_bool(settings_pack::rate_limit_ip_overhead, false);
    // Where to ask for people without a tracker. One of them alone is often silent.
    p.set_str(settings_pack::dht_bootstrap_nodes, "dht.libtorrent.org:25401,router.bittorrent.com:6881,dht.transmissionbt.com:6881,router.utorrent.com:6881,router.bt.ouinet.work:6881");
    // A torrent whose files are still being chosen wants nothing yet, which must not end its connections.
    p.set_bool(settings_pack::close_redundant_connections, false);
    p.set_int(settings_pack::min_reconnect_time, 10);
    // Snifang decides what runs.
    for (auto s : {settings_pack::active_downloads, settings_pack::active_seeds, settings_pack::active_limit}) p.set_int(s, -1);
    session = std::make_unique<lt::session>(std::move(params));
}

void close_session(std::string const& state_dir) {
    write_file(state_dir + "/network.dat", lt::write_session_params_buf(session->session_state(lt::session_handle::save_dht_state), lt::session_handle::save_dht_state));
    session.reset();
}

void configure(std::map<std::string, std::string> const& s) {
    wanted = s;
    bound = get("adapter").empty() ? "" : adapter(get("adapter"));
    if (!get("adapter").empty() && bound.empty()) session->pause();
    apply();
    watch_network();
}

void watch_network() {
    static auto looked = std::chrono::steady_clock::time_point{};
    auto const name = get("adapter");
    if (!name.empty() && std::chrono::steady_clock::now() - looked > std::chrono::seconds(3)) {
        looked = std::chrono::steady_clock::now();
        auto const now = adapter(name);
        if (!now.empty() && now != bound) { bound = now; apply(); }
        if (now.empty() && !bound.empty()) { session->pause(); bound.clear(); apply(); }
    }
    bool const missing = !name.empty() && bound.empty();
    if (missing != waiting) {
        waiting = missing;
        if (missing) session->pause(); else session->resume();
        say(Json("network").flag("missing", missing));
    }
}

Json& Json::raw(char const* key, std::string const& value) {
    body += (body.empty() ? "\"" : ",\"") + std::string(key) + "\":" + value;
    return *this;
}

Json& Json::str(char const* key, std::string const& value) {
    // Names come from strangers.
    std::string const clean = proper(value);
    std::string out = "\"";
    for (unsigned char c : clean) {
        if (c == '"' || c == '\\') { out += '\\'; out += char(c); }
        else if (c < 0x20 || c == 0x7f) out += ' ';
        else out += char(c);
    }
    return raw(key, out + "\"");
}

void say(Json const& j) {
    auto const line = j.text() + "\n";
    std::fwrite(line.data(), 1, line.size(), stdout);
    std::fflush(stdout);
}

std::vector<std::string> split(std::string const& text, char by) {
    std::vector<std::string> out(1);
    for (char c : text) {
        if (c == by) out.emplace_back();
        else if (c != '\r') out.back() += c;
    }
    return out;
}

std::string decode(std::string const& text) {
    auto const digit = [](char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'A' && c <= 'F' ? c - 'A' + 10 : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1; };
    std::string out;
    for (size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '%' && i + 2 < text.size() && digit(text[i + 1]) >= 0 && digit(text[i + 2]) >= 0) {
            out += char(digit(text[i + 1]) * 16 + digit(text[i + 2]));
            i += 2;
        } else out += text[i];
    }
    return out;
}

std::int64_t number(std::string const& text) { return std::max(0ll, std::strtoll(text.c_str(), nullptr, 10)); }

std::vector<char> read_file(std::string const& path) {
    std::vector<char> out;
    FILE* f = open_file(path, false);
    if (!f) return out;
    char part[65536];
    while (size_t const n = std::fread(part, 1, sizeof part, f)) out.insert(out.end(), part, part + n);
    std::fclose(f);
    return out;
}

bool write_file(std::string const& path, std::vector<char> const& data) {
    auto const fresh = path + ".new";
    FILE* f = open_file(fresh, true);
    if (!f) return false;
    bool ok = std::fwrite(data.data(), 1, data.size(), f) == data.size();
#ifdef _WIN32
    ok = std::fclose(f) == 0 && ok;
    return ok && MoveFileExW(long_path(fresh).c_str(), long_path(path).c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
#else
    ok = std::fflush(f) == 0 && fsync(fileno(f)) == 0 && ok;
    ok = std::fclose(f) == 0 && ok;
    return ok && std::rename(fresh.c_str(), path.c_str()) == 0;
#endif
}

#ifdef _WIN32
void remove_file(std::string const& path) { DeleteFileW(long_path(path).c_str()); }

bool cut_off(std::string const& marker) {
    WIN32_FILE_ATTRIBUTE_DATA a;
    if (!GetFileAttributesExW(long_path(marker).c_str(), GetFileExInfoStandard, &a)) return false;
    FILETIME now;
    GetSystemTimeAsFileTime(&now);
    auto const t = [](FILETIME f) { return (std::uint64_t(f.dwHighDateTime) << 32 | f.dwLowDateTime) / 10000; };
    return t(a.ftLastWriteTime) < t(now) - GetTickCount64();
}

void mark_downloaded(std::string const& path) {
    HANDLE const h = CreateFileW((long_path(path) + L":Zone.Identifier").c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return;
    char const text[] = "[ZoneTransfer]\r\nZoneId=3\r\n";
    DWORD n;
    WriteFile(h, text, sizeof text - 1, &n, nullptr);
    CloseHandle(h);
}
#else
void remove_file(std::string const& path) { unlink(path.c_str()); }

bool cut_off(std::string const& marker) {
    struct stat s;
    timespec now, up;
    if (stat(marker.c_str(), &s) != 0 || clock_gettime(CLOCK_REALTIME, &now) != 0 || clock_gettime(CLOCK_BOOTTIME, &up) != 0) return false;
    return s.st_mtim.tv_sec < now.tv_sec - up.tv_sec;
}

/// Linux has no such mark. Downloaded programs cannot be run before the user allows it.
void mark_downloaded(std::string const&) {}
#endif

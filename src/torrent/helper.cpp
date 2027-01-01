// Downloads torrents for Snifang, as a program of its own. Built on libtorrent.
//
// Snifang starts it when there is a torrent and talks to it over standard input and output. A
// command is one line of words, each percent-encoded. An answer is one line of JSON. When the input
// ends, because Snifang quit or crashed, it saves where it is and stops too.
//
//   set KEY VALUE ...             how to connect, see `configure`
//   add ID FOLDER ASK ORDER LINK  starts or goes on; LINK is a magnet link or a .torrent file
//   files ID all|0,3,5-9          what to download
//   list ID                       sends the list of files again
//   order ID 0|1                  from the start to the end, or the rarest parts first
//   move ID FOLDER NAME           puts the finished files there, under that name
//   stop ID                       lets go of it but remembers where it was
//   forget ID                     lets go of it for good
//   quit
#include "helper.hpp"

#include <libtorrent/alert_types.hpp>
#include <libtorrent/load_torrent.hpp>
#include <libtorrent/magnet_uri.hpp>
#include <libtorrent/peer_info.hpp>
#include <libtorrent/read_resume_data.hpp>
#include <libtorrent/session_stats.hpp>
#include <libtorrent/torrent_info.hpp>
#include <libtorrent/torrent_status.hpp>
#include <libtorrent/write_resume_data.hpp>

#include <algorithm>
#include <condition_variable>
#include <cstdio>
#include <deque>
#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#else
#include <unistd.h>
#endif
#include <iostream>
#include <map>
#include <mutex>
#include <thread>

using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;

namespace {

#ifdef _WIN32
constexpr char SLASH = '\\';
constexpr char SLASHES[] = "\\/";
#else
constexpr char SLASH = '/'; // a backslash may be part of a name
constexpr char SLASHES[] = "/";
#endif
constexpr int CELLS = 48;
constexpr size_t MOST_PEOPLE = 24;
constexpr int ENOUGH = 10; // people to have before the DHT is left alone
constexpr auto TICK = 500ms;
constexpr auto SAVE = 15s;

struct Torrent {
    lt::torrent_handle h;
    bool chosen = false;  // the user said which files, or all are wanted
    bool listed = false;  // the list of files was sent
    int asked = 0;        // how often the DHT was asked for people, and when to ask again
    Clock::time_point ask{};
    bool done = false;
    bool moving = false;
    std::string move_to;  // the finished file or folder, once moved
    std::string leaving;  // the answer to give when libtorrent has let go of the files
    std::map<std::string, int> people;  // numbers that stay the same for each connection
    Clock::time_point saved = Clock::now();
};

std::string state_dir;
std::map<int, Torrent> torrents;
bool pex = true;

std::string state_file(int id, char const* ending) { return state_dir + "/" + std::to_string(id) + ending; }

void fail(int id, std::string const& why) { say(Json("error").num("id", id).str("why", why)); }

int id_of(lt::torrent_handle const& h) {
    for (auto const& [id, t] : torrents) if (t.h == h) return id;
    return 0;
}

// The marker tells an orderly stop from a power cut, after which the disk may lack some data.
void save(int id, Torrent& t, bool stopping) {
    t.saved = Clock::now();
    if (!t.h.is_valid() || !t.h.torrent_file()) return;
    auto const data = lt::write_resume_data_buf(t.h.get_resume_data(lt::torrent_handle::save_info_dict | lt::torrent_handle::flush_disk_cache));
    if (!stopping) write_file(state_file(id, ".busy"), {});
    write_file(state_file(id, ".resume"), data);
    if (stopping) remove_file(state_file(id, ".busy"));
}

/// The first part of a path in the torrent: its folder, or its only file.
std::string top_of(std::string const& path) { return path.substr(0, path.find_first_of(SLASHES)); }

/// The name of its folder or only file, and the largest file that is wanted.
std::pair<std::string, std::string> describe(Torrent& t) {
    auto const info = t.h.torrent_file();
    auto const& fs = info->layout();
    auto const renamed = t.h.get_renamed_files();
    lt::filenames const names(fs, renamed);
    auto const wanted = t.h.get_file_priorities();
    std::string top, largest;
    std::int64_t most = -1;
    for (auto i : fs.file_range()) {
        size_t const at = size_t(int(i));
        if (fs.pad_file_at(i)) continue;
        if (top.empty()) top = top_of(names.file_path(i));
        if ((at >= wanted.size() || wanted[at] != lt::dont_download) && fs.file_size(i) > most) { most = fs.file_size(i); largest = names.file_path(i); }
    }
    return {top, largest};
}

/// The magnet link, without the people connected now and without the choice of files.
std::string link_of(Torrent& t) {
    auto p = t.h.get_resume_data();
    p.peers.clear();
    p.file_priorities.clear();
    return lt::make_magnet_uri(p);
}

void list_files(int id, Torrent& t, bool asked) {
    auto const info = t.h.torrent_file();
    if (!info) return;
    if (!t.listed) save(id, t, false); // the .torrent file is not needed from here on
    t.listed = true;
    auto const& fs = info->layout();
    auto const renamed = t.h.get_renamed_files();
    lt::filenames const names(fs, renamed);
    auto const wanted = t.h.get_file_priorities();
    std::string files;
    for (auto i : fs.file_range()) {
        if (fs.pad_file_at(i)) continue;
        auto path = names.file_path(i);
        std::replace(path.begin(), path.end(), SLASH, '/');
        size_t const at = size_t(int(i));
        Json f;
        f.num("no", int(i)).str("path", path).num("size", fs.file_size(i)).flag("wanted", at >= wanted.size() || wanted[at] != lt::dont_download);
        files += (files.empty() ? "" : ",") + f.text();
    }
    say(Json("files").num("id", id).flag("asked", asked).str("name", describe(t).first).str("link", link_of(t)).raw("files", "[" + files + "]"));
}

bool same_torrent(lt::add_torrent_params const& a, lt::add_torrent_params const& b) {
    auto const x = a.ti ? a.ti->info_hashes() : a.info_hashes, y = b.ti ? b.ti->info_hashes() : b.info_hashes;
    return (x.has_v1() && y.has_v1() && x.v1 == y.v1) || (x.has_v2() && y.has_v2() && x.v2 == y.v2);
}

void add(int id, std::string const& folder, bool ask, bool in_order, std::string const& link) {
    if (torrents.count(id)) return;
    lt::error_code ec;
    lt::add_torrent_params p;
    if (link.rfind("magnet:", 0) == 0) p = lt::parse_magnet_uri(link, ec);
    else {
        auto const data = read_file(link);
        if (data.empty()) return fail(id, "the .torrent file is gone");
        p = lt::load_torrent_buffer(data, ec, lt::load_torrent_limits{});
    }
    if (ec) return fail(id, "this is not a torrent that can be read (" + ec.message() + ")");
    bool resumed = false;
    std::vector<char> const before = read_file(state_file(id, ".resume"));
    if (!before.empty()) {
        lt::error_code bad;
        auto was = lt::read_resume_data(before, bad);
        // The number may have belonged to another torrent once.
        resumed = !bad && was.ti && !was.save_path.empty() && same_torrent(p, was);
        if (resumed) p = std::move(was);
    }
    if (!resumed) {
        p.save_path = folder;
        if (ask) {
            p.flags |= lt::torrent_flags::default_dont_download;
            if (p.ti) p.file_priorities.assign(size_t(p.ti->num_files()), lt::dont_download);
        }
    }
    p.part_file_dir.clear();
    p.flags &= ~(lt::torrent_flags::auto_managed | lt::torrent_flags::paused | lt::torrent_flags::sequential_download | lt::torrent_flags::disable_pex);
    p.flags |= lt::torrent_flags::duplicate_is_error;
    if (in_order) p.flags |= lt::torrent_flags::sequential_download;
    if (!pex) p.flags |= lt::torrent_flags::disable_pex;
    auto const h = ses().add_torrent(std::move(p), ec);
    if (ec) return fail(id, ec == lt::errors::duplicate_torrent ? "this torrent is already in the list" : ec.message());
    Torrent t;
    t.h = h;
    t.chosen = !ask;
    if (resumed && cut_off(state_file(id, ".busy"))) h.force_recheck();
    torrents.emplace(id, std::move(t));
}

void choose(Torrent& t, std::string const& which) {
    auto const info = t.h.torrent_file();
    if (!info) return;
    std::vector<lt::download_priority_t> p(size_t(info->num_files()), which == "all" ? lt::default_priority : lt::dont_download);
    if (which != "all") {
        for (auto const& part : split(which, ',')) {
            auto const ends = split(part, '-');
            size_t const from = size_t(number(ends[0])), to = ends.size() > 1 ? size_t(number(ends[1])) : from;
            for (size_t i = from; i <= to && i < p.size(); ++i) p[i] = lt::default_priority;
        }
    }
    t.h.prioritize_files(p);
    // Until now it wanted nothing, so others may have hung up. Call them again.
    if (!t.chosen) t.h.force_reannounce(0, -1, lt::torrent_handle::ignore_min_interval);
    t.chosen = true;
    t.done = false;
    t.saved = {};
}

void move(int id, Torrent& t, std::string const& folder, std::string const& name) {
    auto const info = t.h.torrent_file();
    if (!info || t.moving) return;
    auto const& fs = info->layout();
    auto const renamed = t.h.get_renamed_files();
    lt::filenames const names(fs, renamed);
    for (auto i : fs.file_range()) {
        if (fs.pad_file_at(i)) continue;
        auto const path = names.file_path(i);
        auto const top = top_of(path);
        if (top != name) t.h.rename_file(i, name + path.substr(top.size()));
    }
    t.moving = true;
    t.move_to = folder + SLASH + name;
    t.h.move_storage(folder, lt::move_flags_t::fail_if_exist);
}

void leave(int id, Torrent& t, bool forget) {
    if (!t.leaving.empty()) return;
    if (!forget) save(id, t, true);
    t.leaving = forget ? "forgotten" : "stopped";
    ses().remove_torrent(t.h, forget ? lt::session::delete_partfile : lt::remove_flags_t{});
}

/// Windows then asks before a program from the internet runs, as with any other download.
void mark(Torrent& t, std::string const& folder) {
    auto const info = t.h.torrent_file();
    auto const& fs = info->layout();
    auto const renamed = t.h.get_renamed_files();
    lt::filenames const names(fs, renamed);
    auto const wanted = t.h.get_file_priorities();
    for (auto i : fs.file_range()) {
        size_t const at = size_t(int(i));
        if (fs.pad_file_at(i) || (at < wanted.size() && wanted[at] == lt::dont_download)) continue;
        mark_downloaded(names.file_path(i, folder));
    }
}

char const* stage_of(lt::torrent_status const& s, Torrent const& t) {
    if (s.state == lt::torrent_status::checking_files || s.state == lt::torrent_status::checking_resume_data) return "Checking the files";
    if (!s.has_metadata) return "Looking for the list of files";
    if (!t.chosen) return "choose";
    if (t.moving) return "Moving the files";
    if (s.num_peers == 0 && !s.is_finished) return "Looking for people who have it";
    return "";
}

std::string cells_of(lt::torrent_status const& s) {
    int const n = s.pieces.size();
    std::string out;
    for (int c = 0; n > 0 && c < CELLS; ++c) {
        int const from = int(std::int64_t(n) * c / CELLS), to = std::max(from + 1, int(std::int64_t(n) * (c + 1) / CELLS));
        int have = 0;
        for (int i = from; i < to; ++i) have += s.pieces[lt::piece_index_t(i)] ? 1 : 0;
        out += (c ? "," : "") + std::to_string(have * 100 / (to - from));
    }
    return "[" + out + "]";
}

std::string people_of(Torrent& t) {
    std::vector<lt::peer_info> all;
    t.h.get_peer_info(all);
    all.erase(std::remove_if(all.begin(), all.end(), [](auto const& p) { return bool(p.flags & (lt::peer_info::connecting | lt::peer_info::handshake)); }), all.end());
    std::sort(all.begin(), all.end(), [](auto const& a, auto const& b) { return a.payload_down_speed + a.payload_up_speed > b.payload_down_speed + b.payload_up_speed; });
    if (all.size() > MOST_PEOPLE) all.resize(MOST_PEOPLE);
    std::string out;
    for (auto const& p : all) {
        bool const web = p.connection_type != lt::peer_info::standard_bittorrent;
        std::string const who = web ? p.client : p.pid.to_string() + p.client;
        int const no = t.people.emplace(who, int(t.people.size()) + 1).first->second;
        Json j;
        j.num("no", no).str("name", web ? "A web server" : p.client.empty() ? "Unknown program" : p.client).num("got", p.total_download);
        out += (out.empty() ? "" : ",") + j.text();
    }
    return "[" + out + "]";
}

/// A torrent that is added while the DHT starts would only be looked up there after 15 minutes.
void find_people(lt::torrent_status const& s, Torrent& t) {
    if (s.is_finished || s.num_peers >= ENOUGH || Clock::now() < t.ask || !ses().is_dht_running()) return;
    t.h.force_dht_announce();
    t.ask = Clock::now() + (t.asked++ < 5 ? 5s : 120s);
}

void tick(int id, Torrent& t) {
    if (!t.leaving.empty() || !t.h.is_valid()) return;
    auto const s = t.h.status(lt::torrent_handle::query_pieces);
    if (s.errc) {
        fail(id, s.errc.message());
        return leave(id, t, false);
    }
    bool const checking = s.state == lt::torrent_status::checking_files || s.state == lt::torrent_status::checking_resume_data;
    find_people(s, t);
    if (s.has_metadata && !t.listed) list_files(id, t, false);
    say(Json("tick").num("id", id).str("stage", stage_of(s, t)).num("got", s.total_wanted_done).num("total", s.total_wanted)
        .num("sent", s.all_time_upload).num("up", s.upload_payload_rate).num("peers", s.num_peers).num("seeds", s.num_seeds)
        .num("all_seeds", std::max({s.num_complete, s.num_seeds, 0})).num("all_leechers", std::max({s.num_incomplete, s.num_peers - s.num_seeds, 0}))
        .num("shared_s", lt::total_seconds(s.finished_duration)).raw("cells", cells_of(s)).raw("people", people_of(t)));
    // Right after the choice it still wants nothing, which is not the same as being finished.
    bool const something = s.total_wanted > 0 || (s.has_metadata && t.h.torrent_file()->total_size() == 0);
    if (t.chosen && !t.done && !checking && something && s.is_finished && s.total_wanted_done == s.total_wanted) {
        t.done = true;
        save(id, t, false);
        auto const [name, largest] = describe(t);
        say(Json("done").num("id", id).str("name", name).str("largest", largest));
    }
    if (Clock::now() - t.saved > SAVE && !checking && t.h.need_save_resume_data()) save(id, t, false);
}

void handle(lt::alert const* a) {
    if (auto const* m = lt::alert_cast<lt::storage_moved_alert>(a)) {
        int const id = id_of(m->handle);
        if (!id) return;
        Torrent& t = torrents[id];
        t.moving = false;
        mark(t, m->storage_path());
        save(id, t, false);
        say(Json("moved").num("id", id).str("path", t.move_to));
    } else if (auto const* f = lt::alert_cast<lt::storage_moved_failed_alert>(a)) {
        int const id = id_of(f->handle);
        if (!id) return;
        torrents[id].moving = false;
        fail(id, "the files could not be moved to their folder (" + f->error.message() + ")");
        leave(id, torrents[id], false);
    } else if (auto const* r = lt::alert_cast<lt::torrent_removed_alert>(a)) {
        int const id = id_of(r->handle);
        if (!id) return;
        bool const forget = torrents[id].leaving == "forgotten";
        torrents.erase(id);
        if (forget) for (auto e : {".resume", ".busy", ".torrent"}) remove_file(state_file(id, e));
        say(Json("gone").num("id", id));
    } else if (auto const* e = lt::alert_cast<lt::metadata_failed_alert>(a)) {
        (void)e; // another peer may still have the right one
    }
}

/// Returns false when it is time to quit.
bool obey(std::vector<std::string> const& w) {
    if (w.empty()) return true;
    if (w[0] == "quit") return false;
    if (w[0] == "set") {
        std::map<std::string, std::string> s;
        for (size_t i = 1; i + 1 < w.size(); i += 2) s[w[i]] = w[i + 1];
        pex = s["pex"] != "0";
        for (auto& [id, t] : torrents) {
            if (pex) t.h.unset_flags(lt::torrent_flags::disable_pex); else t.h.set_flags(lt::torrent_flags::disable_pex);
        }
        configure(s);
        return true;
    }
    if (w.size() < 2) return true;
    int const id = int(number(w[1]));
    if (w[0] == "add" && w.size() == 6) { add(id, w[2], w[3] == "1", w[4] == "1", w[5]); return true; }
    auto const at = torrents.find(id);
    if (at == torrents.end()) {
        // Nothing to let go of, so that is done already.
        if (w[0] == "forget") for (auto e : {".resume", ".busy", ".torrent"}) remove_file(state_file(id, e));
        if (w[0] == "stop" || w[0] == "forget") say(Json("gone").num("id", id));
        return true;
    }
    Torrent& t = at->second;
    if (!t.leaving.empty()) return true;
    if (w[0] == "files" && w.size() == 3) choose(t, w[2]);
    else if (w[0] == "list") list_files(id, t, true);
    else if (w[0] == "order" && w.size() == 3) {
        if (w[2] == "1") t.h.set_flags(lt::torrent_flags::sequential_download); else t.h.unset_flags(lt::torrent_flags::sequential_download);
    }
    else if (w[0] == "move" && w.size() == 4) move(id, t, w[2], w[3]);
    else if (w[0] == "stop") leave(id, t, false);
    else if (w[0] == "forget") leave(id, t, true);
    return true;
}

} // namespace

int main(int argc, char** argv) {
#ifdef _WIN32
    _setmode(_fileno(stdin), _O_BINARY);
    _setmode(_fileno(stdout), _O_BINARY);
#endif
    if (argc != 2) {
        std::fputs("This belongs to Snifang, which starts it for torrents.\n", stderr);
        return 2;
    }
    state_dir = decode(argv[1]);
#ifndef _WIN32
    // Each distribution keeps its certificates elsewhere, and OpenSSL in here only knows where it was built.
    for (auto* file : {"/etc/ssl/certs/ca-certificates.crt", "/etc/pki/tls/certs/ca-bundle.crt", "/etc/ssl/ca-bundle.pem", "/etc/ssl/cert.pem"})
        if (access(file, R_OK) == 0) { setenv("SSL_CERT_FILE", file, 0); break; }
#endif
    std::mutex lock;
    std::deque<std::string> lines;
    bool ended = false;
    std::thread([&] {
        std::string line;
        while (std::getline(std::cin, line)) { std::lock_guard g(lock); lines.push_back(line); }
        std::lock_guard g(lock);
        ended = true;
    }).detach();
    open_session(state_dir);
    say(Json("ready"));
    auto next = Clock::now();
    bool go = true;
    while (go) {
        ses().wait_for_alert(100ms);
        std::vector<lt::alert*> alerts;
        ses().pop_alerts(&alerts);
        for (auto const* a : alerts) handle(a);
        std::deque<std::string> now;
        { std::lock_guard g(lock); now.swap(lines); if (ended && now.empty()) go = false; }
        for (auto const& l : now) {
            std::vector<std::string> words;
            for (auto const& w : split(l, ' ')) if (!w.empty()) words.push_back(decode(w));
            try { if (go) go = obey(words); } catch (std::exception const& e) {
                if (words.size() > 1) fail(int(number(words[1])), e.what());
            }
        }
        if (Clock::now() < next) continue;
        next = Clock::now() + TICK;
        watch_network();
        for (auto& [id, t] : torrents) try { tick(id, t); } catch (std::exception const& e) { fail(id, e.what()); }
    }
    for (auto& [id, t] : torrents) if (t.leaving.empty()) try { save(id, t, true); } catch (std::exception const&) {}
    close_session(state_dir);
    std::fflush(stdout);
    // The thread that reads commands may still be waiting for one.
    _exit(0);
}

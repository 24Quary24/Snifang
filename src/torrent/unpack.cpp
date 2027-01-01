// Opens archives for Snifang on Linux. Takes the arguments that Snifang gives to the tar of Windows:
//
//   snifang-unpack -xf ARCHIVE -C FOLDER [--strip-components=N] [PATTERN ...]
//
// Nothing ever lands outside the folder.
#include <archive.h>
#include <archive_entry.h>

#include <clocale>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fnmatch.h>
#include <memory>
#include <string>
#include <unistd.h>
#include <vector>

namespace {

int fail(char const* why) {
    std::fprintf(stderr, "snifang-unpack: %s\n", why ? why : "unknown error");
    return 1;
}

/// The name without "./" in front and without its first folders, or "" when nothing is left.
std::string shorten(std::string path, int strip) {
    while (path.rfind("./", 0) == 0) path.erase(0, 2);
    for (; strip > 0; --strip) {
        auto const at = path.find('/');
        if (at == std::string::npos) return "";
        path.erase(0, at + 1);
    }
    return path;
}

} // namespace

int main(int argc, char** argv) {
    std::string from, to;
    int strip = 0;
    std::vector<std::string> patterns;
    for (int i = 1; i < argc; ++i) {
        std::string const a = argv[i];
        if (a == "-xf" && i + 1 < argc) from = argv[++i];
        else if (a == "-C" && i + 1 < argc) to = argv[++i];
        else if (a.rfind("--strip-components=", 0) == 0) strip = std::atoi(a.c_str() + 19);
        else patterns.push_back(shorten(a, 0));
    }
    if (from.empty() || to.empty()) return fail("This belongs to Snifang, which starts it for archives.");
    if (!std::setlocale(LC_ALL, "C.UTF-8")) std::setlocale(LC_ALL, "");
    auto const in = std::unique_ptr<archive, int (*)(archive*)>(archive_read_new(), archive_read_free);
    auto const out = std::unique_ptr<archive, int (*)(archive*)>(archive_write_disk_new(), archive_write_free);
    archive_read_support_filter_all(in.get());
    archive_read_support_format_all(in.get());
    archive_write_disk_set_options(out.get(), ARCHIVE_EXTRACT_TIME | ARCHIVE_EXTRACT_SECURE_NODOTDOT | ARCHIVE_EXTRACT_SECURE_SYMLINKS | ARCHIVE_EXTRACT_SECURE_NOABSOLUTEPATHS);
    if (archive_read_open_filename(in.get(), from.c_str(), 1 << 16) != ARCHIVE_OK) return fail(archive_error_string(in.get()));
    if (chdir(to.c_str()) != 0) return fail("the folder is not there");
    std::vector<bool> found(patterns.size());
    for (;;) {
        archive_entry* e = nullptr;
        int r = archive_read_next_header(in.get(), &e);
        if (r == ARCHIVE_EOF) break;
        if (r < ARCHIVE_WARN) return fail(archive_error_string(in.get()));
        char const* name = archive_entry_pathname(e);
        if (!name) return fail("a file has no readable name");
        auto const path = shorten(name, 0);
        bool wanted = patterns.empty();
        for (size_t i = 0; i < patterns.size(); ++i) if (fnmatch(patterns[i].c_str(), path.c_str(), 0) == 0) { wanted = true; found[i] = true; }
        auto const as = shorten(path, strip);
        if (!wanted || as.empty()) continue;
        archive_entry_set_pathname(e, as.c_str());
        if (char const* link = archive_entry_hardlink(e)) { auto const other = shorten(link, strip); archive_entry_set_hardlink(e, other.c_str()); }
        r = archive_read_extract2(in.get(), e, out.get());
        if (r < ARCHIVE_WARN) return fail(archive_error_string(out.get()) ? archive_error_string(out.get()) : archive_error_string(in.get()));
    }
    for (bool f : found) if (!f) return fail("a file is not in the archive");
    if (archive_write_close(out.get()) < ARCHIVE_WARN) return fail(archive_error_string(out.get()));
    return 0;
}

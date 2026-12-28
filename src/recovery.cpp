// recovery.cpp - see recovery.hpp.
#include "recovery.hpp"

#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <ctime>
#include <filesystem>
#include <sstream>

#include "box.hpp"
#include "document.hpp"

namespace fs = std::filesystem;

// ------------------------------------------------------------ the one file ---
// Everything goes in a single file because one file can be replaced in a single step (see
// write_file). With several, a crash between two of them would leave a copy whose parts
// don't belong together.
//
// It's a list of pieces. Each starts with a line saying what it is and how many bytes its
// name and contents take up, so the contents can be anything at all: we never have to search
// them for an end marker, or "escape" characters that would confuse us.

static const std::string first_line = "glider-recovery 1\n";  // 1 is the version

static void add_piece(std::string& out, const char* kind, const std::string& name, const std::string& body) {
    out += std::string(kind) + " " + std::to_string(name.size()) + " " + std::to_string(body.size()) + "\n" + name + body + "\n";
}

std::string pack_rescue(const Rescue& r) {
    std::string out = first_line;
    add_piece(out, "path", "", r.path);
    add_piece(out, "document", "", r.text);
    for (auto& entry : r.library) add_piece(out, "library", entry.first, entry.second);
    for (auto& entry : r.code) {
        add_piece(out, "code", entry.first, entry.second.text);
        add_piece(out, "code-saved", entry.first, entry.second.saved);
    }
    return out;
}

bool unpack_rescue(const std::string& packed, Rescue& r) {
    r = Rescue{};
    if (packed.compare(0, first_line.size(), first_line) != 0) return false;
    size_t at = first_line.size();
    while (at < packed.size()) {
        // 1. The line that describes the piece.
        const size_t end = packed.find('\n', at);
        if (end == std::string::npos) return false;
        std::istringstream line(packed.substr(at, end - at));
        std::string kind;
        size_t name_size = 0, body_size = 0;
        if (!(line >> kind >> name_size >> body_size)) return false;
        at = end + 1;
        // 2. Is it all there? Subtracting, rather than adding the sizes together, means that a
        //    ridiculous size in a damaged file can't overflow and look reasonable.
        const size_t left = packed.size() - at;
        if (name_size > left || body_size > left - name_size) return false;
        const std::string name = packed.substr(at, name_size), body = packed.substr(at + name_size, body_size);
        at += name_size + body_size + 1;  // and the new line after it
        // 3. Names become file names in the library, so they must be proper ones.
        if (kind == "path") r.path = body;
        else if (kind == "document") r.text = body;
        else if (!valid_library_name(name)) return false;
        else if (kind == "library") r.library[name] = body;
        else if (kind == "code") r.code[name].text = body;
        else if (kind == "code-saved") r.code[name].saved = body;
    }
    return true;
}

// ----------------------------------------------------------------- locking ---
// How do we tell a crashed Glider's folder from that of one still running in another window?
// Each holds a lock on a file in its folder. The kernel lets go of a program's locks when it
// ends, HOWEVER it ends, so a lock that we can take belonged to a Glider that has gone. (The
// process number wouldn't do: they get used again, particularly after a restart.)

// Returns a file descriptor, which holds the lock until it's closed, or -1.
static int take_lock(const std::string& folder, bool create) {
    // CLOEXEC: don't let programs that we start, such as the browser, inherit it. They'd
    // hold on to the lock after we'd gone.
    const int fd = open((folder + "/lock").c_str(), O_RDWR | O_CLOEXEC | (create ? O_CREAT : 0), 0600);
    if (fd < 0) return -1;
    if (flock(fd, LOCK_EX | LOCK_NB) == 0) return fd;  // NB, "non-blocking": don't wait for it
    close(fd);
    return -1;
}

static void remove_folder(const std::string& folder) {
    std::error_code ec;
    fs::remove(folder + "/copy", ec);  // first, as without this the rest means nothing
    fs::remove_all(folder, ec);
}

// ---------------------------------------------------------------- our copy ---

Recovery::~Recovery() {
    if (lock >= 0) close(lock);
}

bool Recovery::keep(const Rescue& r, const std::string& drafts) {
    std::error_code ec;
    // 1. The first time, make our folder, and lock it before there's a copy in it: a folder
    //    without a copy is ignored, so nobody can mistake it for an abandoned one.
    if (ours.empty()) {
        const std::string start = folder + "/" + time_stamp() + "-" + std::to_string(getpid());
        std::string name = start;
        for (int n = 2; fs::exists(name, ec); ++n) name = start + "-" + std::to_string(n);
        if (!fs::create_directories(name, ec)) return false;
        lock = take_lock(name, true);
        if (lock < 0) {
            fs::remove_all(name, ec);
            return false;
        }
        ours = name;
    }

    // 2. Any new images, before the text that mentions them. They never change once made.
    bool fine = true;
    if (!drafts.empty() && fs::is_directory(drafts + "/images", ec)) {
        fs::create_directories(ours + "/images", ec);
        for (auto& image : fs::directory_iterator(drafts + "/images", ec)) {
            const fs::path to = fs::path(ours) / "images" / image.path().filename();
            if (fs::exists(to, ec)) continue;
            if (!fs::copy_file(image.path(), to, ec)) {
                fs::remove(to, ec);  // not half of one, or we wouldn't try again
                fine = false;
            }
        }
    }

    // 3. The rest, unless it's just what we wrote last time.
    std::string packed = pack_rescue(r);
    if (packed == written) return fine;
    if (!write_file(ours + "/copy", packed)) return false;
    written = std::move(packed);
    return fine;
}

void Recovery::drop() {
    if (ours.empty()) return;
    remove_folder(ours);
    if (lock >= 0) close(lock);
    lock = -1;
    ours.clear();
    written.clear();
}

// ------------------------------------------------------------ other people's ---

std::vector<Recovery::Found> Recovery::find() const {
    std::vector<std::pair<time_t, Found>> all;
    std::error_code ec;
    for (auto& entry : fs::directory_iterator(folder, ec)) {
        Found found;
        found.folder = entry.path().string();
        // 1. Is there a copy, and has its owner gone? Take the lock for a moment to find out.
        struct stat copy {};
        if (found.folder == ours || stat((found.folder + "/copy").c_str(), &copy) != 0) continue;
        const int held = take_lock(found.folder, true);
        if (held < 0) continue;
        std::string packed;
        const bool good = read_file(found.folder + "/copy", packed) && unpack_rescue(packed, found.rescue);
        close(held);
        if (!good) continue;  // leave it alone: somebody might be able to mend it by hand
        // 2. When was it made, and has the real file been saved since?
        char text[64];
        std::strftime(text, sizeof text, "%A %d %B, %H:%M", std::localtime(&copy.st_mtime));
        found.when = text;
        struct stat real {};
        found.file_is_newer = !found.rescue.path.empty() && stat(found.rescue.path.c_str(), &real) == 0 && real.st_mtime > copy.st_mtime;
        all.push_back({copy.st_mtime, std::move(found)});
    }
    std::sort(all.begin(), all.end(), [](auto& a, auto& b) { return a.first > b.first; });
    std::vector<Found> out;
    for (auto& entry : all) out.push_back(std::move(entry.second));
    return out;
}

Recovery::Claim::Claim(const Found& found) : folder(found.folder), lock(take_lock(found.folder, false)) {}

Recovery::Claim::~Claim() {
    if (lock >= 0) close(lock);
}

void Recovery::Claim::remove() {
    if (lock >= 0) remove_folder(folder);
}

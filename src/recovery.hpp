// recovery.hpp - a spare copy of unsaved work, in case Glider or the computer stops suddenly.
//
// It never touches the user's own files. While something is unsaved, a copy goes in a folder
// of its own, and it's thrown away once the work is saved or deliberately discarded. So if
// there's a copy lying about when Glider starts, the last run can't have ended properly.
//
//   .glider-recovery/2026-12-28-101500-4242/   one folder for each running Glider
//       lock      held for as long as that Glider is running
//       copy      everything unsaved, in one file
//       images/   pictures pasted into a document that hasn't been saved anywhere yet
#pragma once

#include <map>
#include <string>
#include <vector>

// Everything that would be lost.
struct Rescue {
    std::string path;  // where the document was last saved, in full, or "" if it never was
    std::string text;  // the document, or "" if only library code was unsaved
    std::map<std::string, std::string> library;  // library groups with unsaved edits
    struct Code {
        std::string text, saved;  // as it was being edited, and as it was in the file
    };
    std::map<std::string, Code> code;  // the same for library boxes written in Scheme
};

// To and from the contents of the file called "copy".
std::string pack_rescue(const Rescue& r);
bool unpack_rescue(const std::string& packed, Rescue& r);

class Recovery {
public:
    explicit Recovery(std::string folder) : folder(std::move(folder)) {}
    ~Recovery();  // lets go of the lock, but leaves any copy where it is
    Recovery(const Recovery&) = delete;

    // Write our copy, replacing the last. `drafts` is the document's temporary folder, or "".
    // False if it couldn't be written, in which case the last one is still there.
    bool keep(const Rescue& r, const std::string& drafts);
    // There's nothing unsaved any more, so throw our copy away.
    void drop();

    // What earlier runs left behind, newest first. Skips any Glider that's still running.
    struct Found {
        std::string folder;
        Rescue rescue;
        std::string when;            // in words, for the user
        bool file_is_newer = false;  // the real document has been saved since
    };
    std::vector<Found> find() const;

    // Two Gliders might offer the same copy. Whoever claims it first may use it or remove it.
    // The claim lasts as long as this object does.
    class Claim {
    public:
        explicit Claim(const Found& found);
        ~Claim();
        Claim(const Claim&) = delete;
        explicit operator bool() const { return lock >= 0; }
        void remove();  // delete the copy for good

    private:
        std::string folder;
        int lock;
    };

private:
    std::string folder;   // the one that holds everybody's
    std::string ours;     // the one inside it that's ours, or "" if we don't need one yet
    std::string written;  // what our copy says, so as not to write the same thing again
    int lock = -1;
};

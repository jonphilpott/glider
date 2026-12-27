// listener.hpp - typing Scheme while a patch runs.
//
// The Scheme half is scheme/listener.scm. A listener box and the listener panel share
// everything here except where they run their lines (see also commands.cpp).
#pragma once

#include <deque>
#include <string>
#include <vector>

#include "box.hpp"
#include "script.hpp"

// One thing that was typed, and what came of it.
struct Entry {
    std::string source;
    bool live = false;     // run again whenever an input arrives (boxes only)
    std::string printed;   // from (display ...)
    std::string result;    // the answer as text
    std::string error;
    std::optional<Value> value;  // the answer itself; none if there wasn't one, or if
                                 // this entry was read from a file and hasn't been run
};

// The page of entries, and the line being typed.
struct Transcript {
    std::vector<Entry> entries;
    std::string typed;
    size_t recall = 0;     // how far back the up arrow has gone; 0 is "not at all"
    bool focus = false;    // put the cursor here at the next frame
    // For scrolling:
    float height = 0;      // how tall the entries were when last drawn
    size_t drawn = 0;      // how many there were
    int jump = 0;          // for this many more frames, scroll to the newest
};

// What the user asked for this frame.
struct Asked {
    std::string line;      // something to run, or ""
    int toggle_live = -1;  // which entry's live mark was clicked, or -1
};
// Draw it all. Entries taller than `most` scroll, and the line being typed stays put
// underneath. `in_box` adds the live marks.
Asked draw_transcript(Transcript& t, float width, float most, float zoom, bool in_box);

// Are all the brackets closed? If not, Enter should start a new line instead.
bool brackets_closed(const std::string& text);

// Run Scheme text, or a prepared procedure, and fill in `entry`. Whatever it sent
// with (emit out ...) is added to `sent`, and patch changes to `changes`.
struct Outcome {
    bool stopped = false;      // it took too long
    std::vector<Value> sent;
    SCM changes = SCM_EOL;     // only valid while this is a local variable, as that is
                               // where the garbage collector looks
};
Outcome run_scheme(const Kept& session, SCM code, const Value* arriving, double time, SCM world, int limit, Entry& entry);

class ListenerBox : public Box {
public:
    ListenerBox();
    void process(Context& ctx) override;
    void wake(Context& ctx) override;
    bool draw_face(float zoom) override;

    // A saved patch can contain code. It must not run just because the file was
    // opened, so a listener stays asleep until the document lets it start.
    bool asleep() const;
    void rouse();
    void clear_history();
    void type(const std::string& line);  // as if the user had typed it

    Transcript page;

private:
    Kept session;           // our private Scheme names
    Kept live_code;         // the live entry, compiled
    std::deque<std::string> waiting;
    std::string written;    // the "history" setting as we last read or wrote it
    bool awake = false, rousing = false, relive = false;
    bool changed = false;   // we altered our setting, so the patch needs saving

    void read_history();
    void write_history();
    void run(Context& ctx, SCM code, Entry& entry, bool quietly);
    void prepare_live();
    void run_live(Context& ctx);
};

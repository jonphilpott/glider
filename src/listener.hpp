// listener.hpp - typing Scheme while a patch runs.
//
// The Scheme half is scheme/listener.scm. This file has the listener panel's page, and
// what it shares with notebooks (notebook.cpp). commands.cpp runs the panel's lines.
#pragma once

#include <optional>
#include <string>
#include <vector>

#include "box.hpp"
#include "script.hpp"

// One thing that was typed, and what came of it.
struct Entry {
    std::string source;
    bool live = false;     // run again whenever an input arrives (notebooks only)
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

// Draw it all. Entries taller than `most` scroll, and the line being typed stays put
// underneath. Returns a line to run, or "".
std::string draw_transcript(Transcript& t, float width, float most, float zoom);

// An entry's answer: what it printed, then its result or what went wrong. Click it to
// look inside. `faded` is for answers that are out of date.
void draw_answer(const Entry& e, float zoom, bool faded);

// How many brackets are still open at the end of this text? (Counting unfinished text in
// quotes as one.) It's below 0 if there are too many closing ones.
int open_brackets(const std::string& text);
// Are all the brackets closed? If not, Enter should start a new line instead.
bool brackets_closed(const std::string& text);

// Run Scheme text, or a prepared procedure, and fill in `entry`. Whatever it sent
// with (emit out ...) is added to `sent`, and patch changes to `changes`. `positions` are
// for its controls, or SCM_BOOL_F if it can't have any.
struct Outcome {
    bool stopped = false;      // it took too long
    std::vector<Value> sent;
    SCM changes = SCM_EOL;     // only valid while this is a local variable, as that is
                               // where the garbage collector looks
    SCM controls = SCM_EOL;    // sliders and so on; the same goes for this
};
Outcome run_scheme(const Kept& session, SCM code, const Value* arriving, double time, SCM world, SCM positions,
                   int limit, Entry& entry);

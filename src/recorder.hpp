// recorder.hpp - records sound to a WAV file. The box that uses it is in synth.cpp.
//
// Writing to a disk can take a while, now and then, and the sound thread must never wait
// (see audio.hpp). The window's thread is no good either, as it stops when the window is
// hidden. So a recording has a thread to itself:
//
//   sound thread  --put()-->  a big ring of samples  --writer thread-->  the file
#pragma once

#include <atomic>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

class Recording {
public:
    ~Recording() { stop(); }
    // Begin a new file. Returns what went wrong, or "". It never writes over an old file.
    std::string start(const std::string& file);
    void stop();  // finish the file. The sound thread may still be calling put()

    bool running() const { return on.load(); }
    double seconds() const;                       // how long it is so far
    // Did anything go wrong while recording? Safe to ask at any time.
    enum class Trouble { None, Disk, Gap, Full };
    Trouble trouble() const { return wrong.load(); }

    // Sound thread only.
    void put(const float* left, const float* right, int count);

private:
    static constexpr size_t frames = 1 << 19;  // about 11 seconds, in case the disk is busy
    std::vector<float> ring = std::vector<float>(frames * 2);
    std::atomic<size_t> added{0}, removed{0};  // as in Audio's queue: each has one writer
    std::atomic<bool> on{false};
    std::atomic<bool> putting{false};          // the sound thread is inside put()
    std::atomic<bool> quit{false};
    std::atomic<size_t> written{0};            // frames
    std::atomic<Trouble> wrong{Trouble::None};
    std::ofstream out;
    std::thread writer;

    void write_all();
    void drain();
    void header();
};

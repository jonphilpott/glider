// recorder.cpp - see recorder.hpp.
#include "recorder.hpp"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <filesystem>

#include "audio.hpp"

namespace fs = std::filesystem;

// ------------------------------------------------------------ the WAV file ---
// A WAV file is a short header and then all the samples, left and right by turns. We store
// each as a 32-bit "float", which keeps everything: even sound that's too loud for the
// speakers can be turned down later without harm.

static constexpr uint32_t frame_bytes = 2 * sizeof(float);
static constexpr uint32_t header_bytes = 58;

// Numbers in a WAV file have their smallest byte first, whatever the computer does.
static void put16(std::string& s, uint32_t v) { s += (char)(v & 255); s += (char)(v >> 8 & 255); }
static void put32(std::string& s, uint32_t v) { put16(s, v & 65535); put16(s, v >> 16); }

// It says how long the sound is, so it's written again as the recording grows. Then even if
// the power goes off, everything up to the last few moments can be played.
void Recording::header() {
    const uint32_t frames_now = (uint32_t)written.load(), bytes = frames_now * frame_bytes;
    std::string h = "RIFF";
    put32(h, header_bytes - 8 + bytes);
    h += "WAVEfmt ";
    put32(h, 18);
    put16(h, 3);                         // 3 means "samples are floats"
    put16(h, 2);                         // channels
    put32(h, sound_rate);
    put32(h, sound_rate * frame_bytes);  // bytes per second
    put16(h, frame_bytes);
    put16(h, 32);                        // bits per sample
    put16(h, 0);
    h += "fact";
    put32(h, 4);
    put32(h, frames_now);
    h += "data";
    put32(h, bytes);
    out.seekp(0);
    out.write(h.data(), (std::streamsize)h.size());
    out.seekp(0, std::ios::end);
}

// ---------------------------------------------------------------- threads ---

std::string Recording::start(const std::string& file) {
    stop();
    std::error_code ec;
    if (fs::exists(file, ec)) return file + " already exists";
    if (fs::path(file).has_parent_path()) fs::create_directories(fs::path(file).parent_path(), ec);
    out = std::ofstream(file, std::ios::binary);
    written = 0;
    header();
    if (!out) return "cannot write " + file;
    wrong = Trouble::None;
    removed = added.load();
    quit = false;
    writer = std::thread([this] { write_all(); });
    on = true;
    return "";
}

void Recording::stop() {
    if (!writer.joinable()) return;
    on = false;
    // The sound thread may have looked at `on` just before we changed it. Let it finish.
    while (putting) std::this_thread::yield();
    quit = true;
    writer.join();
    out.close();
}

double Recording::seconds() const { return (double)written.load() / sound_rate; }

void Recording::put(const float* left, const float* right, int count) {
    putting = true;
    if (on) {
        const size_t at = added.load(std::memory_order_relaxed);
        if (at + count - removed.load(std::memory_order_acquire) > frames) {
            wrong = Trouble::Gap;  // the disk can't keep up, so this bit is lost
        } else {
            for (int i = 0; i < count; ++i) {
                ring[(at + i) % frames * 2] = left[i];
                ring[(at + i) % frames * 2 + 1] = right[i];
            }
            added.store(at + count, std::memory_order_release);
        }
    }
    putting = false;
}

void Recording::write_all() {
    size_t said = 0;
    while (!quit) {
        drain();
        if (written - said > sound_rate) {  // once a second
            header();
            out.flush();
            said = written;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    drain();
    header();
    out.flush();
    if (!out) wrong = Trouble::Disk;
}

// Write whatever is waiting.
void Recording::drain() {
    // The header has only 32 bits for the size, which comes to about three hours.
    const size_t most = (UINT32_MAX - header_bytes) / frame_bytes;
    size_t at = removed.load(std::memory_order_relaxed);
    const size_t end = added.load(std::memory_order_acquire);
    while (at != end) {
        // Up to the end of the ring, and then round again from its beginning.
        const size_t here = at % frames, count = std::min(end - at, frames - here);
        if (wrong != Trouble::Disk && written + count <= most) {
            out.write(reinterpret_cast<const char*>(&ring[here * 2]), (std::streamsize)(count * frame_bytes));
            if (out) written += count;
            else wrong = Trouble::Disk;
        } else if (wrong != Trouble::Disk) {
            wrong = Trouble::Full;
        }
        at += count;
        removed.store(at, std::memory_order_release);
    }
}

// A buffer travels through the document as a Scheme value. Only native copies
// cross into the audio thread. Files, tables and waveforms are prepared here.
#include "sampling.hpp"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>

#include "imgui.h"
#include "pt/osc/harmonic.h"
#include "pt/osc/wavetable.h"
#include "pt/sample/audio_buffer.h"
#include "pt/sample/wav.h"
#include "script.hpp"
#include "theme.hpp"

namespace dsp {
namespace {

using Buffer = pt::AudioBuffer;

SCM pack(const Buffer& b) {
    SCM channels = scm_c_make_vector(b.channels(), SCM_BOOL_F);
    for (int c = 0; c < b.channels(); ++c) {
        SCM samples = scm_make_f32vector(scm_from_size_t(b.frames()), SCM_UNDEFINED);
        scm_t_array_handle h;
        size_t n;
        ssize_t step;
        float* p = scm_f32vector_writable_elements(samples, &h, &n, &step);
        std::copy_n(b.channel(c), n, p);
        scm_array_handle_release(&h);
        scm_c_vector_set_x(channels, c, samples);
    }
    return scm_call_2(scheme_procedure("glider-make-buffer"), scm_from_double(b.sampleRate()), channels);
}

Value as_value(SCM buffer) {
    return from_scheme(scm_call_1(scheme_procedure("value->plain"), buffer));
}

// No Guile calls here. In particular, the file and the byte vector have both
// been released before we create any Scheme objects.
const char* decode(const std::string& path, Buffer& b) {
    std::error_code ec;
    if (path.find('\0') != std::string::npos || !std::filesystem::is_regular_file(path, ec))
        return "No such WAV file";
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    const auto size = in.tellg();
    if (size <= 0) return "Cannot read WAV file";
    if (size > 64 * 1024 * 1024) return "WAV file exceeds 64 MiB";
    std::vector<uint8_t> bytes((size_t)size);
    if (!in.seekg(0).read((char*)bytes.data(), size) || !pt::decodeWav(bytes.data(), bytes.size(), b) ||
        !b.frames() || b.channels() > 64 || b.sampleRate() > 1000000)
        return "Unsupported or empty WAV file";
    for (int c = 0; c < b.channels(); ++c)
        for (size_t i = 0; i < b.frames(); ++i)
            if (!std::isfinite(b.channel(c)[i])) return "Non-finite WAV sample";
    return nullptr;
}

// A Guile primitive. Guile can leave nonlocally (including a time limit),
// so let its unwinder own the temporary buffer even on the normal return.
SCM load_wav(SCM file) {
    scm_dynwind_begin((scm_t_dynwind_flags)0);
    auto* b = new Buffer;
    scm_dynwind_unwind_handler([](void* p) { delete static_cast<Buffer*>(p); }, b, SCM_F_WIND_EXPLICITLY);
    const char* error = decode(from_scheme_text(file), *b);
    SCM result = error ? scm_from_utf8_string(error) : pack(*b);
    scm_dynwind_end();
    return result;
}

// A flat list is one channel. A list of lists gives one row per channel.
bool unpack(const Value& v, Buffer& b, std::string& error) {
    error = "Expected a buffer or a nonempty list of samples";
    if (v.list()) {
        const List& rows = **v.list();
        if (rows.empty()) return false;
        bool nested = rows.front().list();
        size_t n = nested ? (*rows.front().list())->size() : rows.size();
        if (!n || (nested && rows.size() > 64)) return false;
        if (nested) for (const Value& row : rows)
            if (!row.list() || (*row.list())->size() != n) {
                error = "All channels need the same length";
                return false;
            }
        b.init(n, nested ? (int)rows.size() : 1, sound_rate);
        for (int c = 0; c < b.channels(); ++c) {
            const List& samples = nested ? **rows[c].list() : rows;
            for (size_t i = 0; i < n; ++i) {
                auto* x = samples[i].number();
                if (!x || !std::isfinite((float)*x)) return false;
                b.write(c, i, (float)*x);
            }
        }
    } else if (v.thing()) {
        SCM parts = scm_call_1(scheme_procedure("glider-buffer-parts"), to_scheme(v));
        if (scm_is_false(parts)) return false;
        SCM channels = scm_c_vector_ref(parts, 1);
        const int count = (int)scm_c_vector_length(channels);
        const float rate = scm_to_double(scm_c_vector_ref(parts, 0));
        if (count < 1 || count > 64 || !(rate >= 1 && rate <= 1000000)) return false;
        for (int c = 0; c < count; ++c) {
            SCM samples = scm_c_vector_ref(channels, c);
            if (!scm_is_true(scm_f32vector_p(samples))) return false;
            size_t n = scm_to_size_t(scm_f32vector_length(samples));
            if (!n || (c && b.frames() != n)) return false;
            if (!c) b.init(n, count, rate);
            scm_t_array_handle h;
            ssize_t step;
            const float* p = scm_f32vector_elements(samples, &h, &n, &step);
            if (step == 1) std::copy_n(p, n, b.channel(c));
            else for (size_t i = 0; i < n; ++i) b.write(c, i, p[(ssize_t)i * step]);
            scm_array_handle_release(&h);
        }
    } else return false;
    error.clear();
    return true;
}

struct BufferBox : Box {
    std::string status;
    bool typing = false;
    BufferBox() {
        about = "Holds samples from a notebook or a WAV file. Enter a path relative to Glider and press Load.";
        add_input("data", Type::Any, "a list, buffer, file name or a bang to send the current buffer again");
        add_setting("file", "", "path to a WAV file, loaded when this document opens");
        add_output("data", Type::Any, "the buffer", Flow::Value);
        add_output("frames", Type::Number, "number of samples per channel", Flow::Value);
        add_output("rate", Type::Number, "sample rate in Hz", Flow::Value);
        fire = true;
    }
    void send(Context& ctx, const Value& v) {
        if (v.is_bang() && last_out.count(0)) {
            for (int i = 0; i < 3; ++i) ctx.emit(i, last_out.at(i));
            return;
        }
        Value data = v;
        if (v.text()) {
            SCM result = load_wav(to_scheme(v));
            if (scm_is_string(result)) {
                status = from_scheme_text(result);
                return;
            }
            data = as_value(result);
        }
        if (data.list()) {
            Buffer b;
            if (!unpack(data, b, status)) return;
            data = as_value(pack(b));
        }
        SCM parts = data.thing() ? scm_call_1(scheme_procedure("glider-buffer-parts"), to_scheme(data)) : SCM_BOOL_F;
        if (scm_is_false(parts)) {
            status = "Expected samples or a WAV path";
            return;
        }
        SCM channels = scm_c_vector_ref(parts, 1);
        size_t frames = scm_to_size_t(scm_f32vector_length(scm_c_vector_ref(channels, 0)));
        status = std::to_string(frames) + " frames, " + std::to_string(scm_c_vector_length(channels)) + " ch";
        ctx.emit(0, data);
        ctx.emit(1, double(frames));
        ctx.emit(2, scm_to_double(scm_c_vector_ref(parts, 0)));
    }
    void wake(Context& ctx) override {
        if (!typing && !str("file").empty()) send(ctx, str("file"));
        typing = false;
    }
    void process(Context& ctx) override { if (input(0)) send(ctx, *input(0)); }
    bool draw_face(float zoom) override {
        const bool changed = text_widget(*this, "file", zoom);
        typing = changed;
        if (ImGui::Button("Load")) {
            typing = false;
            fire = true;
        }
        if (!status.empty()) ImGui::TextUnformatted(status.c_str());
        return changed;
    }
};

// Three slots: the main thread owns back, the sound thread owns front, and
// either may exchange its slot for the middle one. Only the main thread ever
// destroys a table. Several edits before the next block collapse to the last.
template<class T>
struct Tables {
    std::shared_ptr<T> slots[3];
    static constexpr int ready = 4;
    std::atomic<int> middle{1};
    int back = 2, front = 0;
    void publish(std::shared_ptr<T> next) {
        slots[back] = std::move(next);
        back = middle.exchange(back | ready) & ~ready;
    }
    bool update() {
        if (!(middle.load() & ready)) return false;
        front = middle.exchange(front) & ~ready;
        return true;
    }
    T* get() const { return slots[front].get(); }
};

struct DataBox : SoundBox {
    std::string problem;
    Value previous;
    std::shared_ptr<const Buffer> last;
    virtual std::function<void()> prepare(const Buffer&, std::string&) = 0;

    std::function<void()> change(const Value& v, std::string& error) {
        if (last && same_value(previous, v)) return {};
        if (last && previous.thing() && v.thing()) {
            // A slider can rebuild a sound description around the same long
            // recording. Its Scheme wrapper is new, but the samples are not.
            SCM parts = scheme_procedure("glider-buffer-parts");
            SCM a = scm_call_1(parts, to_scheme(previous)), b = scm_call_1(parts, to_scheme(v));
            if (scm_is_true(b) && scm_is_eq(scm_c_vector_ref(a, 1), scm_c_vector_ref(b, 1)) &&
                scm_to_double(scm_c_vector_ref(a, 0)) == scm_to_double(scm_c_vector_ref(b, 0))) return {};
        }
        auto data = std::make_shared<Buffer>();
        if (!unpack(v, *data, error)) return {};
        if (last && data->frames() == last->frames() && data->channels() == last->channels() &&
            data->sampleRate() == last->sampleRate()) {
            int c = 0;
            for (; c < data->channels(); ++c)
                if (!std::equal(data->channel(c), data->channel(c) + data->frames(), last->channel(c))) break;
            if (c == data->channels()) return {};
        }
        auto apply = prepare(*data, error);
        if (!apply) return {};
        return [this, v, data, apply] {
            previous = v;
            last = data;
            apply();
        };
    }
    void process(Context& ctx) override {
        int key = (int)inputs.size() - 1;
        if (arrived.count(key) && input(key)) {
            problem.clear();
            if (auto apply = change(*input(key), problem)) apply();
        }
        SoundBox::process(ctx);
    }
    bool draw_face(float zoom) override {
        bool changed = SoundBox::draw_face(zoom);
        if (!problem.empty()) ImGui::TextUnformatted(problem.c_str());
        return changed;
    }
};

struct HarmonicUnit : Unit {
    pt::HarmonicOscillator osc;
    Tables<std::vector<float>> weights;
    float hz = -1;
    HarmonicUnit(std::vector<Knob> k) : Unit(std::move(k), 1) { osc.init(sound_rate); }
    void process(const Sound& s) override {
        if (weights.update()) osc.setAmplitudes(weights.get()->data(), (int)weights.get()->size());
        for (int i = 0; i < s.count; ++i) {
            const float next = limit(s.in[0][i], 0, 20000);
            if (hz != next) osc.setFrequency(hz = next);
            s.out[0][i] = osc.process();
        }
    }
};

struct HarmonicBox : DataBox {
    HarmonicBox() {
        about = "Adds up to 32 harmonics of one pitch. Give it a list of their strengths.";
        dial("freq", 220, 0, 20000, "fundamental in Hz");
        add_input("data", Type::Any, "one weight per harmonic, starting with the fundamental");
        signal_out("out", "the sum of the harmonics");
        unit = std::make_shared<HarmonicUnit>(knobs());
    }
    std::function<void()> prepare(const Buffer& b, std::string& error) override {
        if (b.frames() > 32 || b.channels() != 1) {
            error = "Expected 1 to 32 weights";
            return {};
        }
        auto weights = std::make_shared<std::vector<float>>(b.channel(0), b.channel(0) + b.frames());
        return [this, weights] { static_cast<HarmonicUnit&>(*unit).weights.publish(weights); };
    }
};

struct WavetableUnit : Unit {
    Tables<pt::WavetableOscillator> waves;
    WavetableUnit(std::vector<Knob> k) : Unit(std::move(k), 1) {}
    void process(const Sound& s) override {
        waves.update();
        auto* osc = waves.get();
        for (int i = 0; i < s.count; ++i) {
            if (osc) {
                osc->setFrequency(limit(s.in[0][i], 0.01f, 12000));
                osc->setMorph(limit(s.in[1][i], 0, 1));
            }
            s.out[0][i] = osc ? osc->process() : 0;
        }
    }
};

struct WavetableBox : DataBox {
    WavetableBox() {
        about = "Repeats a waveform. Send a list of samples or a bank of waves to blend between.";
        dial("freq", 220, 0.01, 12000, "cycles per second");
        dial("morph", 0, 0, 1, "from the first wave to the last");
        add_input("data", Type::Any, "one cycle per channel, or a list of equal length lists");
        signal_out("out", "the repeating wave");
        unit = std::make_shared<WavetableUnit>(knobs());
    }
    std::function<void()> prepare(const Buffer& b, std::string& error) override {
        if (b.frames() < 2 || b.frames() > 1048576) {
            error = "Use 2 to 1048576 samples per cycle";
            return {};
        }
        std::vector<float> flat;
        for (int c = 0; c < b.channels(); ++c)
            flat.insert(flat.end(), b.channel(c), b.channel(c) + b.frames());
        auto osc = std::make_shared<pt::WavetableOscillator>();
        osc->init(sound_rate);
        osc->loadWaves(flat.data(), (int)b.frames(), b.channels());
        return [this, osc] { static_cast<WavetableUnit&>(*unit).waves.publish(osc); };
    }
};

struct Playback : Unit {
    Tables<Buffer> buffers;
    const bool indexed;
    Edge edge;
    double cursor = 0;
    bool restart = false, playing = false;

    Playback(std::vector<Knob> k, bool read) : Unit(std::move(k), 2), indexed(read) {}
    void trigger(int, float value, bool bang) override { if (bang || value > 0) restart = true; }
    void process(const Sound& s) override {
        if (buffers.update()) restart = true;
        auto* b = buffers.get();
        if (!b) {
            for (int c = 0; c < 2; ++c) std::fill_n(s.out[c], s.count, 0);
            return;
        }
        bool loop = s.in[indexed ? 1 : 2][0] > 0.5f;
        if (loop != b->looping()) b->setLooping(loop);
        const double frames = b->frames();
        for (int i = 0; i < s.count; ++i) {
            double step = 0;
            if (indexed) {
                cursor = limit(s.in[0][i], -1e9f, 1e9f);
                playing = true;
            } else {
                step = limit(s.in[1][i], -64, 64) * double(b->sampleRate()) / sound_rate;
                if (edge.rises(s.in[0][i]) || restart) {
                    cursor = step < 0 ? frames - 1 : 0;
                    restart = false;
                    playing = true;
                }
                if (loop) {
                    cursor -= std::floor(cursor / frames) * frames;
                    playing = true;
                } else if (cursor < 0 || cursor >= frames) playing = false;
            }
            for (int c = 0; c < 2; ++c) s.out[c][i] = playing ? b->read(c, cursor) : 0;
            cursor += step;
        }
    }
};

struct PlaybackBox : DataBox {
    explicit PlaybackBox(bool indexed) {
        if (indexed) {
            about = "Reads a buffer at a frame number. Fractional positions blend four nearby samples.";
            dial("frame", 0, -1e9, 1e9, "position in frames, starting at 0");
            choice("mode", {"clamp", "loop"}, "stop at the ends or wrap in either direction");
        } else {
            about = "Plays a buffer when it arrives. Hit it to start again.";
            trigger_in("hit", "a bang, positive number or rising gate starts again");
            // A new take chooses its starting end from the sign of speed.
            // Gliding from an old negative speed would begin a forward take at its end.
            dial("speed", 1, -64, 64, "1 for normal pitch, 0 to freeze, -1 to reverse", 0);
            choice("mode", {"once", "loop"}, "play once or repeat");
        }
        add_input("data", Type::Any, "a buffer or list of samples");
        signal_out("left", "first channel");
        signal_out("right", "second channel, or the first again for mono");
        unit = std::make_shared<Playback>(knobs(), indexed);
    }
    std::function<void()> prepare(const Buffer& b, std::string&) override {
        auto samples = std::make_shared<Buffer>(b);
        return [this, samples] { static_cast<Playback&>(*unit).buffers.publish(samples); };
    }
};
struct SampleBox : PlaybackBox { SampleBox() : PlaybackBox(false) {} };
struct ReadBox : PlaybackBox { ReadBox() : PlaybackBox(true) {} };

// The document owns the buffer while idle or finished. From start to finish
// only the sound thread touches it. The next take begins after the handoff.
struct WriteUnit : Unit {
    enum State { Idle, Recording, Done };
    std::atomic<State> state{Idle};
    Buffer take;
    size_t at = 0;
    long long finished = 0;
    WriteUnit(std::vector<Knob> k) : Unit(std::move(k), 0) {}
    void process(const Sound& s) override {
        if (state.load() != Recording) return;
        for (int i = 0; i < s.count; ++i) {
            take.write(0, at, s.in[0][i] + (1 - s.wired[0]) * s.in[1][i]);
            take.write(1, at, s.in[1][i] + (1 - s.wired[1]) * s.in[0][i]);
            if (++at == take.frames()) {
                finished = s.first + i;
                state.store(Done);
                return;
            }
        }
    }
};

struct WriteBox : SoundBox {
    WriteBox() {
        about = "Records a fixed length of sound in memory and sends the finished buffer.";
        signal_in("left", "the sound or its left side");
        signal_in("right", "optional second channel");
        add_input("record", Type::Bang, "a bang records one take. Wait for it to finish before starting again");
        add_setting("seconds", 1.0, "length of the next take, up to 60 seconds");
        add_output("data", Type::Any, "the finished stereo buffer", Flow::Value);
        unit = std::make_shared<WriteUnit>(knobs());
    }
    WriteUnit& writer() { return static_cast<WriteUnit&>(*unit); }
    void start() {
        auto& w = writer();
        if (w.state.load() != WriteUnit::Idle) return;
        double seconds = limit(num("seconds"), 1.0f / sound_rate, 60);
        w.take.init(std::max(1L, std::lround(seconds * sound_rate)), 2, sound_rate);
        w.at = 0;
        w.state.store(WriteUnit::Recording);
    }
    void process(Context& ctx) override {
        SoundBox::process(ctx);
        if (arrived.count(2)) start();
    }
    bool read_sound(long long until, long long& sample, Value& v) override {
        auto& w = writer();
        if (w.state.load() != WriteUnit::Done || w.finished >= until) return false;
        // A completed take remains useful after a pause, unlike an old beat.
        sample = until - 1;
        v = as_value(pack(w.take));
        w.state.store(WriteUnit::Idle);
        return true;
    }
    bool draw_face(float zoom) override {
        bool changed = number_widget(*this, "seconds", zoom, 0.01f);
        if (writer().state.load() == WriteUnit::Idle) {
            if (ImGui::Button("Record")) start();
        } else ImGui::TextUnformatted("Recording...");
        return changed;
    }
};

struct WaveformBox : Box {
    Buffer data;
    std::string error;
    int columns = 0;
    struct Range { float low, high; };
    std::vector<Range> peaks;
    WaveformBox() {
        about = "Shows a whole buffer, with the first two channels on separate lines.";
        add_input("data", Type::Any, "a buffer or a list of samples");
        add_setting("width", 280.0, "width of the waveform");
        add_setting("height", 0.0, "height, or 0 to choose automatically");
        resizable = true;
    }
    void process(Context&) override {
        columns = 0;
        if (input(0) && !unpack(*input(0), data, error)) data = {};
    }
    // Cache the extrema for each pixel so long takes need only one pass.
    void measure(int width) {
        columns = width;
        peaks.clear();
        for (int c = 0; c < std::min(2, data.channels()); ++c) {
            const float* samples = data.channel(c);
            float last = samples[0];
            for (int x = 0; x < columns; ++x) {
                size_t a = data.frames() * x / columns;
                size_t b = std::max(a + 1, data.frames() * (x + 1) / columns);
                Range r{last, last};
                for (size_t i = a; i < b; ++i) {
                    last = samples[i];
                    r.low = std::min(r.low, last);
                    r.high = std::max(r.high, last);
                }
                peaks.push_back(r);
            }
        }
    }
    bool draw_face(float zoom) override {
        if (!data.frames()) {
            ImGui::TextUnformatted(error.empty() ? "Waiting for samples" : error.c_str());
            return false;
        }
        int channels = std::min(2, data.channels());
        float width = std::clamp(num("width"), min_box_width, max_box_width) * zoom;
        float height = (num("height") > 0 ? std::clamp(num("height"), min_box_height, max_box_height) : 95 * channels) * zoom;
        int n = std::max(1, (int)width);
        if (n != columns) measure(n);
        const ImVec2 at = ImGui::GetCursorScreenPos();
        ImGui::Dummy({width, height});
        auto* draw = ImGui::GetWindowDrawList();
        float half = height / (2 * channels);
        for (int c = 0; c < channels; ++c) {
            float y = at.y + (2 * c + 1) * half;
            draw->AddLine({at.x, y}, {at.x + width, y}, theme().line);
            for (int x = 0; x < n; ++x) {
                auto r = peaks[c * n + x];
                float top = y - limit(r.high, -1, 1) * half;
                float bottom = y - limit(r.low, -1, 1) * half;
                draw->AddLine({at.x + x, top}, {at.x + x, bottom + 1}, theme().ink, 1.3f);
            }
        }
        ImGui::Text("%zu frames   %g Hz", data.frames(), data.sampleRate());
        return false;
    }
};

template<class T>
std::unique_ptr<Box> create() { return std::make_unique<T>(); }

}  // namespace

void install_wav_reader() {
    SCM reader = scm_c_make_gsubr("load-wav", 1, 0, 0, (void*)load_wav);
    scm_call_1(scheme_procedure("glider-install-wav-reader!"), reader);
}

std::function<void()> prepare_data(SoundBox& box, const Value& data, std::string& error) {
    if (auto* b = dynamic_cast<DataBox*>(&box)) return b->change(data, error);
    error = "This sound has no buffer input";
    return {};
}

std::vector<BoxKind> sample_boxes() {
    return {
        {"harmonic", create<HarmonicBox>, "sound: sources"},
        {"wavetable", create<WavetableBox>, "sound: sources"},
        {"buffer", create<BufferBox>, "sound: samples"},
        {"sample", create<SampleBox>, "sound: samples"},
        {"read", create<ReadBox>, "sound: samples"},
        {"write", create<WriteBox>, "sound: samples"},
        {"waveform", create<WaveformBox>, "sound: samples"},
    };
}
}  // namespace dsp

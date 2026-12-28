#pragma once

#include <functional>

#include "synth.hpp"

namespace dsp {
std::vector<BoxKind> sample_boxes();
void install_wav_reader();
// Player validates the whole sound before committing any new tables.
std::function<void()> prepare_data(SoundBox& box, const Value& data, std::string& error);
}  // namespace dsp

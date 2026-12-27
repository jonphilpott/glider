// sound.hpp - a crude beeper. See the README for what comes after it.
#pragma once

#include "box.hpp"

bool start_sound();  // open the speakers; false if there aren't any
void stop_sound();
void sound_note(const Note& note);  // give this to `play_note`

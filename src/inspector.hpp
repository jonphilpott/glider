// inspector.hpp - a window for looking inside any value.
#pragma once

#include <string>

#include "value.hpp"

void inspect(const std::string& label, const Value& v);  // open it on this value
void draw_inspector();                                    // call once a frame

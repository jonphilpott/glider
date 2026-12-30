// emacs.hpp - a small part of Emacs's keys, wherever you write several lines: notebook cells,
// library code and the listener. The README lists them, under "Keys for writing".
//
// ImGui's text field has no idea about any of this, so syntax.cpp's edit_field calls us just
// before the field, from inside it, and just after:
//
//   emacs_before - reads the keys. Moves the cursor there and then, but only makes a note of
//                  any change to the text.
//   emacs_change - makes that change. ImGui only allows it from inside its callback, and in
//                  return adds it to the field's own list of things to undo.
//   emacs_after  - notes how it all ended up, ready for the next key.
#pragma once

#include <string>

#include "imgui.h"

// The modifier for Emacs keys: the one printed "Ctrl" on the keyboard. On macOS, ImGui swaps
// Cmd and Ctrl, so that its ImGuiMod_Ctrl means Cmd and shortcuts such as Cmd+S work as Mac
// users expect. The real Ctrl key then shows up as ImGuiMod_Super.
inline ImGuiKeyChord emacs_ctrl() { return ImGui::GetIO().ConfigMacOSXBehaviors ? ImGuiMod_Super : ImGuiMod_Ctrl; }

void emacs_before(ImGuiID field, bool scheme, bool leaving);
void emacs_change(ImGuiInputTextCallbackData* data);
void emacs_after(ImGuiID field, bool edited);

// Ctrl+N is 1 and Ctrl+P is -1, just like the down and up arrows. Otherwise 0.
int emacs_line();

// Has Ctrl+Space been pressed in this field, so that moving the cursor selects?
bool emacs_selecting(ImGuiID field);

// Did Alt and a letter just type that letter as well? If so, it should be ignored.
bool emacs_stray(unsigned int letter);

// Is one of these fields being written in? Then Ctrl+N, Ctrl+D and Ctrl+Y belong to it.
bool emacs_writing();

// Where one press of a key would take the cursor, given where it is now. An "expression" is
// a whole name, number, piece of text, or everything from a bracket to its partner.
int word_after(const std::string& text, int at);
int word_before(const std::string& text, int at);
int expression_after(const std::string& text, int at);
int expression_before(const std::string& text, int at);

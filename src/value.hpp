// value.hpp - the things that travel down wires.
#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <variant>
#include <vector>

// A "bang" carries no data. It just means "go now" (borrowed from Pure Data).
struct Bang {};

// Any other Scheme value: a procedure, a symbol, a hash table... C++ can't look
// inside, but it can carry one down a wire to another Scheme box. (Only the name is
// needed here; script.hpp says what's in it.)
struct Thing;
using ThingPtr = std::shared_ptr<const Thing>;

// A 2D block of cells, stored row by row in one long array ("row-major order").
// The cell at column x, row y lives at index  y * width + x.
//
// Most grids hold whole numbers from 0 to 255, a byte each, and those are in `cells`.
// But Scheme can put anything in a grid: fractions, symbols, lists. Then `values` is
// Scheme's own row of cells, which goes back to Scheme untouched, and `cells` says how
// dark to draw each one, as that's all we need to know ourselves.
struct Grid {
    int width = 0;
    int height = 0;
    std::vector<uint8_t> cells;
    ThingPtr values;  // nullptr if they're all in `cells`

    // How dark a cell looks, from 0 (paper) to 255 (ink).
    uint8_t shade(size_t i) const { return values ? cells[i] : cells[i] ? 255 : 0; }
};

struct Value;
using List = std::vector<Value>;

// Lists and grids can be big, and one output may feed many boxes. So we pass
// around a shared_ptr (a pointer that counts its users and frees the data when
// the last one goes away) instead of copying the data down every wire. They are
// "const" so that one box cannot change data another box is still looking at.
using ListPtr = std::shared_ptr<const List>;
using GridPtr = std::shared_ptr<const Grid>;

// A picture made of shapes. drawing.hpp says what's in it.
struct Drawing;
using DrawingPtr = std::shared_ptr<const Drawing>;

// std::variant is a "tagged union": it holds exactly ONE of these types at a
// time and remembers which one. It is a safe version of a C union.
struct Value {
    std::variant<Bang, double, std::string, ListPtr, GridPtr, DrawingPtr, ThingPtr> data;

    Value() : data(Bang{}) {}
    Value(Bang b) : data(b) {}
    Value(double d) : data(d) {}
    Value(const char* s) : data(std::string(s)) {}
    Value(std::string s) : data(std::move(s)) {}
    Value(ListPtr l) : data(std::move(l)) {}
    Value(GridPtr g) : data(std::move(g)) {}
    Value(DrawingPtr d) : data(std::move(d)) {}
    Value(ThingPtr t) : data(std::move(t)) {}

    // These return a pointer to the contents if the value is that type,
    // otherwise nullptr. So  `if (auto* n = v.number())`  reads nicely.
    const double* number() const { return std::get_if<double>(&data); }
    const std::string* text() const { return std::get_if<std::string>(&data); }
    const ListPtr* list() const { return std::get_if<ListPtr>(&data); }
    const GridPtr* grid() const { return std::get_if<GridPtr>(&data); }
    const DrawingPtr* drawing() const { return std::get_if<DrawingPtr>(&data); }
    const ThingPtr* thing() const { return std::get_if<ThingPtr>(&data); }
    bool is_picture() const { return grid() || drawing(); }
    bool is_bang() const { return std::holds_alternative<Bang>(data); }
};

// The type written on a port. "Any" accepts (or produces) anything.
// A "Signal" is sound, and never appears as a Value: it doesn't arrive now and then, but
// flows all the time, in its own engine (audio.hpp).
enum class Type { Any, Bang, Number, Text, List, Grid, Drawing, Signal };

inline const char* type_name_of(Type t) {
    static const char* names[] = {"any", "bang", "number", "text", "list", "grid", "drawing", "signal"};
    return names[(int)t];
}

// May a wire run from an output of type `from` to an input of type `to`?
inline bool can_connect(Type from, Type to) {
    // Sound only goes where sound is wanted. (Patch::connect also lets it through the
    // edge of a patch.) But a port for sound takes numbers and bangs as well.
    if (from == Type::Signal) return to == Type::Signal;
    if (to == Type::Signal) return from == Type::Number || from == Type::Bang || from == Type::Any;
    // A bang input treats any arriving value as "go", so it accepts everything.
    return from == to || from == Type::Any || to == Type::Any || to == Type::Bang;
}

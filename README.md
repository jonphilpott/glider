# Glider

A patching canvas for exploring ideas: boxes, wires, patches inside patches, and
boxes you write yourself in a few lines of Scheme.

## Running it

    sudo apt install g++ make libsdl3-dev guile-3.0-dev
    make
    ./glider patches/life.glider     # Life and a sequencer, playing notes
    ./glider patches/demo.glider
    make test

Run it from this folder, as patch paths are relative to where you start it.

## Using the canvas

- Add a box: double-click or right-click empty space, type a name, press Enter.
- Connect: drag from one port to another. Outputs are at the bottom.
- Move the view: drag empty space, or drag with the middle button. Wheel zooms.
- Delete: select a box or wire, press Delete.
- Open a patch box: double-click its title.
- Box menu (right-click a box): delete, save to library, detach, show on parent,
  restart (Scheme boxes).
- Ctrl+N, Ctrl+O, Ctrl+S: new, open, save.
- Ctrl+Z, Ctrl+Shift+Z (or Ctrl+Y): undo, redo.
- Ctrl+D, or the Dark button: switch between light and dark (remembered).

## Boxes so far

- `button`, `number`, `clock`, `counter`, `add`, `noise`, `view`
- `beep`: plays a MIDI note number (60 is middle C)
- `patch`: a box made of boxes
- `in`, `out`, `param`: used inside a patch to make its ports and settings
- Written in Scheme, in `library/`: `life`, `scan` (plays a grid), `sequencer`,
  `slider`

## Writing a box in Scheme

Save this as `library/transpose.scm`, and `transpose` appears in the "add box" menu:

```scheme
(box
  (in note number)
  (in amount number 12)          ; 12 until something is connected
  (out result number)
  (on note (emit result (+ note amount))))
```

Edit it in any editor. When you save, every running copy changes at once and keeps
its state and wires. If there's a mistake, the box says what and on which line, and
the last working version carries on.

**What goes inside `(box ...)`**

- `(in name type)` or `(in name type start-value)`: an input. Its name is a variable
  holding the latest value (`#f` if nothing has arrived and there's no start value).
- `(out name type)`: an output. Add `event` or `value` on the end to declare which it
  sends (see below); otherwise it follows whatever ran the box.
- Types: `any`, `bang`, `number`, `text`, `list`, `grid`.
- `(setting name start-value)`: a number or text, editable on the box and saved with
  the patch. Add `hidden` to save it without showing it.
- `(state name start-value)`: a private variable. It survives edits to the file, but
  is not saved with the patch. Change it with `(set! name value)`.
- `(define ...)`: helpers, which can use all of the above.
- `(on name ...)` or `(on (name name) ...)`: do this when that input or setting
  changes. `(on-input ...)`: do this when any input arrives. An input nobody is waiting
  for is just stored, and gets a grey ring.
- `(on-start ...)`: when the box is created, opened or restarted (not on reload).
- `(on-wake ...)`: when a time asked for with `wake-in` or `wake-at` comes round.
- `(on-press (x y) ...)`, `(on-drag (x y) ...)`, `(on-release (x y) ...)`: the mouse, on
  the box's face. These may set a setting, which is then saved.
- `(face width height ...)`: draw the inside of the box. It is redrawn after the box
  runs.

Every name must be different: an input and an output can't both be `cells`.

**What you can call**

- `(emit output value)`, or `(emit output)` for a bang.
- `(now)`, `(wake-in seconds)`, `(wake-at time)`: exact times, good for rhythm.
- Grids: `(make-grid w h)`, `(grid-build w h (lambda (x y) ...))`, `(grid-ref g x y)`,
  `(grid-set! g x y v)`, `(neighbours g x y)` (sum of the eight around it),
  `grid-width`, `grid-height`, `grid-cells`. Cells are 0 to 255 and edges wrap round.
- Drawing: `line`, `rect`, `circle` (centre and radius), `(text "hi" x y)`,
  `(draw-grid g x y w h)`, `fill`, `no-fill`, `stroke`, `no-stroke`, with the colours
  `ink`, `grey` and `paper`.
- `(clamp value low high)`, and everything in Guile, including its list library
  (SRFI-1) and pattern matching. `(display x)` prints to the terminal.

**Good to know**

- Whole numbers arrive as exact integers, so `(vector-ref v n)` just works.
- A box that runs for more than a second is stopped, and stays stopped until you save
  the file or choose "restart".
- Port names are saved in patch files, so reordering ports is safe, but renaming one
  drops its wires.
- Scheme boxes are ordinary programs and can do anything you can. Only put `.scm` files
  you trust in `library/`. Opening a patch can only run boxes that are in there.

## How patches behave

- Any input runs a box, unless the box marks it "store only" (grey ring).
- A change that reaches a box by two routes runs it once.
- **Values and events.** With a value (a slider), only the latest matters. With an
  event (a bang, a note), every one matters: three notes sent at once make the
  next box run three times. An output can declare which it sends. If it doesn't,
  a box run by an event sends events, so a chord can pass through `add` and stay
  a chord. Cables from outputs that declare events are dotted.
- **Time.** Clock ticks happen at their exact due time, even several between two
  screen refreshes, and boxes are told that time. If the program is held up for
  more than a quarter of a second, the patch pauses instead of racing to catch up.
- A loop is allowed; the value going round arrives at the next tick or frame.
- `in` and `out` ports are ordered left to right by their position.
- Editing a library patch updates every open copy at once, but the library file is
  only written when you save.
- A file that mentions an unknown box or a missing library patch still opens. A
  stand-in keeps its wires and details, so saving again loses nothing.
- Undo covers library patches too, and never restarts boxes that didn't change.
- A value changed through a face shown on the parent belongs to that copy only,
  and for library patches it is not saved.

## Reading the code, in order

1. `src/value.hpp` - what travels down wires
2. `src/box.hpp` - the box API
3. `src/boxes.cpp` - the built-in boxes; add your own here
4. `src/engine.cpp` - which box runs when: waves, events and time
5. `scheme/glider.scm`, `src/script.cpp` - the two halves of Scheme boxes
6. `src/patch.cpp` - patches inside patches
7. `src/document.cpp` - files, the library and undo
8. `src/canvas.cpp`, `src/app.cpp` - drawing and the mouse
9. `src/sound.cpp` - the crude beep, played at exact times
10. `src/theme.cpp` - all colours and fonts; the look follows the BuddhaBox
   patch editor

## Plan

1. Canvas, box API, patches, saving (done)
2. Events, exact timing, undo, forgiving loading (done)
3. Scheme boxes with Guile, plus one crude beep (done)
4. Drawing (below)
5. Markdown sticky notes
6. Proper sound, then whatever takes our fancy (camera, MIDI)

We began with s7 and changed to Guile 3.0: it was four times faster at Life written in
plain Scheme, and s7 couldn't interrupt some endless loops.

### Drawing

A Processing-style API, in the spirit of phosphor and luaplot. `(face ...)` already has
the first few commands. The central idea:
**a drawing is a value that travels down a wire.** A Scheme box records shapes
instead of painting straight to the screen:

```scheme
(draw
  (lambda (w h)
    (push)
    (translate (/ w 2) (/ h 2))
    (rotate angle)
    (no-fill)
    (circle 0 0 40)
    (pop)))
```

- The same recording can be a box's own face, feed a box that rotates or repeats
  it, or be saved as SVG (and later go to the plotter). So custom faces and
  drawing are one API, not two.
- Short names, close to luaplot's: `line`, `polyline`, `rect`, `circle`,
  `ellipse`, `bezier`, `text`, `fill`, `stroke`, `push`, `pop`, `translate`,
  `rotate`, `scale`.
- Ink on paper by default, so it follows dark mode, but any colour is allowed.
- It is a value, not an event: only the latest drawing matters.
- Trails and feedback need remembered pixels, which a list of shapes can't give.
  That will be a separate canvas box. Shaders are a further step.

## Outside code

Dear ImGui is copied in (see `third_party/VERSIONS.txt`). SDL3 and Guile come from the
system's packages.

# Glider

A patching canvas for exploring ideas: boxes, wires, and patches inside patches.

## Running it

    make          # needs g++, make and libsdl3-dev
    ./glider patches/demo.glider
    make test

Run it from this folder, as patch paths are relative to where you start it.

## Using the canvas

- Add a box: double-click or right-click empty space, type a name, press Enter.
- Connect: drag from one port to another. Outputs are at the bottom.
- Move the view: drag empty space, or drag with the middle button. Wheel zooms.
- Delete: select a box or wire, press Delete.
- Open a patch box: double-click its title.
- Box menu (right-click a box): delete, save to library, detach, show on parent.
- Ctrl+N, Ctrl+O, Ctrl+S: new, open, save.
- Ctrl+Z, Ctrl+Shift+Z (or Ctrl+Y): undo, redo.
- Ctrl+D, or the Dark button: switch between light and dark (remembered).

## Boxes so far

- `button`, `number`, `clock`, `counter`, `add`, `noise`, `view`
- `patch`: a box made of boxes
- `in`, `out`, `param`: used inside a patch to make its ports and settings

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
5. `src/patch.cpp` - patches inside patches
6. `src/document.cpp` - files, the library and undo
7. `src/canvas.cpp`, `src/app.cpp` - drawing and the mouse
8. `src/theme.cpp` - all colours and fonts; the look follows the BuddhaBox
   patch editor

## Plan

1. Canvas, box API, patches, saving (done)
2. Events, exact timing, undo, forgiving loading (done)
3. Scheme boxes with s7
   - Each box lives in a `.scm` file and reloads when the file is saved, keeping
     its state, so any editor can be used.
   - A runaway loop must be interruptible.
   - Proved by writing three unlike boxes: Life, a note sequencer, and a slider
     you can click. Plus one crude beep, as timing can't be judged by eye.
4. Drawing (below)
5. Markdown sticky notes
6. Proper sound, then whatever takes our fancy (camera, MIDI)

s7 is already linked in, but so far it only reads patch files.

### Drawing

A Processing-style API, in the spirit of phosphor and luaplot. The central idea:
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

See `third_party/VERSIONS.txt`.

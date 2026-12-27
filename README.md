# Glider

A patching canvas for exploring ideas: boxes, wires, patches inside patches, and
boxes you write yourself in a few lines of Scheme.

## Running it

    sudo apt install g++ make libsdl3-dev guile-3.0-dev
    make
    ./glider patches/life.glider     # Life and a sequencer, playing notes
    ./glider patches/notebook.glider # tune an automaton from a notebook
    ./glider patches/sound.glider    # Life plays the strings, with drums and a drone
    ./glider patches/drawing.glider  # shapes, and a kaleidoscope
    ./glider patches/demo.glider
    make test

Run it from this folder, as patch paths are relative to where you start it.

## Using the canvas

- Add a box: double-click or right-click empty space, type a name, press Enter.
- Connect: drag from one port to another. Outputs are at the bottom.
- Move the view: drag empty space, drag with the middle button, or turn the wheel (with
  Shift for sideways).
- Zoom the canvas: Ctrl and the wheel.
- Anything long in a `notebook` or `view` scrolls when the mouse is over it.
- Drag the bottom right corner of a `notebook`, `note`, `view` or `scope` to resize it. Double-click
  the corner to let it choose its own height again.
- Delete: select a box or wire, press Delete.
- Open a patch box: double-click its title.
- Box menu (right-click a box): rename, inspect its values, delete, save to library,
  detach, show on parent, restart (Scheme boxes), open and run all
  (notebooks).
- Rest the mouse on a port or a box's title to see what it's for and its latest value.
- Ctrl+N, Ctrl+O, Ctrl+S: new, open, save.
- Ctrl+Z, Ctrl+Shift+Z (or Ctrl+Y): undo, redo.
- Ctrl and + or -, or the + and - buttons: make the whole interface bigger or smaller
  (remembered). Ctrl+0: normal size.
- Ctrl+L, or the Listener button: show or hide the listener panel.
- Ctrl+D, or the Dark button: switch between light and dark (remembered).

## Boxes so far

- `button`, `number`, `clock`, `counter`, `add`, `noise`, `view`
- `notebook`, `note`: pages of Scheme and text (see below)
- Sound: `osc`, `pluck`, `kick`, `snare`, `hihat`, `filter`, `envelope`, `gain`, `mix`,
  `delay`, `reverb`, `clip`, `chaos`, `speaker`, `scope`, `synth` (see below)
- `mtof`: turns a MIDI note number into a pitch in Hz
- `beep`: plays a MIDI note number (60 is middle C), with nothing to set up
- `patch`: a box made of boxes
- `in`, `out`, `param`: used inside a patch to make its ports and settings
- Written in Scheme, in `library/`: `life`, `scan` (plays a grid), `sequencer`,
  `slider`, `kaleidoscope`

## Sound

Try `patches/sound.glider`. The smallest patch that makes a noise is `osc` into `speaker`.

- It works like a modular synthesizer. **Thick wires carry sound**, which flows all the
  time; the thin ones carry numbers and bangs, which arrive now and then. One thick wire is
  one channel, so stereo takes two. A `speaker` or `reverb` with only one side plugged in
  uses it for both.
- **Sound ports take numbers and bangs too.** A number turns the knob of the same name, so
  a `slider` can drive a filter. A sound is *added* to the knob: a slow `osc`, made bigger
  with a `gain`, moves a filter's cutoff up and down around where you've set it. The one
  exception is `gain`, which multiplies.
- **Pitches are in Hz.** For note numbers use the `mtof` box, or `(mtof 60)` in Scheme.
  `ftom` goes the other way.
- `pluck` plays a note for each number that arrives, and up to eight can ring together, so
  a chord works. The others play one note at a time.
- For a synth voice: `osc` into `gain` into `speaker`, with an `envelope` plugged into the
  gain. Send the envelope a bang for a quick note, or 1 to hold and 0 to let go.
- Several wires into one port are added together. Loops are fine, with a delay of 64
  samples (about 1.3 ms) each time round.
- What you do by hand, such as pressing a button or turning a knob, is heard straight away.
  Anything triggered by a clock is always heard the same moment later (usually 27 ms), which
  is what keeps the rhythm exact.
- Plugging and unplugging fades over 10 ms, so it doesn't click.
- Sound can go in and out of patches, but not into Scheme, which never runs on the sound
  thread. A limiter protects your ears if things get too loud.

### Sounds written in Scheme

Try `patches/drone.glider`: a whole instrument on one page. Plug a notebook into a `synth`,
and the synth into a `speaker`. Then type a sound into a live cell:

```scheme
(define cutoff (slider 100 5000 800))   ; in one cell

(filter~ (osc~ 110) cutoff 0.5)         ; in a live one
```

- A sound is a **description**, and a value like any other. The `synth` box compares each new
  one with the last and changes only what's different, so moving a slider never restarts it.
- The names end in `~`, as in Pure Data: `osc~`, `noise~`, `pluck~`, `kick~`, `snare~`,
  `hihat~`, `envelope~`, `filter~`, `clip~`, `limit~`, `delay~`, `reverb~`, `chaos~`.
  `(help filter~)` explains each one.
- `+~`, `-~` and `*~` do arithmetic on sounds. Adding mixes them. Anywhere that takes a
  number also takes a sound: `(osc~ (+~ 220 (*~ 5 (osc~ 6))))` is vibrato.
- `(pan~ sound -1)` and `(stereo~ left right)` make stereo, and everything after that works
  on both sides.
- To play notes, send Hz to the synth's `freq`, or 1 and 0 to its `gate`, and use `pitch~`
  and `envelope~`: `(*~ (osc~ pitch~) (envelope~))`.
- With several controls in one cell, each is labelled with the name you `define`.

## Notebooks

A `notebook` box is a page of cells, some Scheme and some text. On the canvas it's a box
like any other. Double-click its title to open it as a full page in its own tab. Try
`patches/notebook.glider`.

- **Enter** starts a new line, **Shift+Enter** runs the cell. You can change any cell and
  run it again. An answer turns faint when it no longer matches its cell.
- **Up and down** move the cursor, and carry on into the next cell from the first or last
  line. **Ctrl+Up** and **Ctrl+Down** go straight there.
- **Ctrl+T** turns the cell you're in from Scheme to text, or back.
- Keywords are bold, comments and brackets grey. A bracket beside the cursor lights up
  with its partner. One that has no partner is drawn white on black.
- **Click the mark beside a cell** for its menu: run, live, add, move, turn into text,
  delete.
- **Text cells** understand Markdown: headings, lists, quotes, code, `---`, **bold** and
  *italic*. Click one to edit it. A `note` box is a notebook with just a text cell: a
  sticky note.
- **Live cells** (the filled ring) run whenever something arrives, or when something they
  use changes.
- **Controls** go under the cell: `(define speed (slider 1 20))`, `(toggle)`,
  `(choice '(a b c))`. Moving one runs its cell again, then the live cells that use it.
  They also work in the middle of something:
  `(let ((n (slider 1 40))) (make-grid n n 1))`.
- `(show 'life-1)` puts the working face of another box from the same patch on the page.
- `in` is the latest value to arrive. Each cell's result goes to the output as it runs, or
  use `(emit out value)`, which can send several things at once, such as a chord.
  `(when test value)` sends nothing if the test fails.
- **Run all** forgets every definition and runs the page from the top, stopping at the
  first problem. It shows whether the page still works without things you've deleted.
- Each notebook has its own private definitions.
- Any Scheme value can go down a wire, even a procedure. Connect a notebook to the `rule`
  input of `life` and run `(lambda (alive n) (if (= n 2) 1 0))`.
- **Right-click a notebook or note** on the canvas to choose its paper: white, yellow,
  green, pink or blue.
- **Escape** stops editing, and keeps what you've written.
- Opening a patch never runs the Scheme inside it until you press **Run**. Then
  definitions, live cells and cells with controls run, but the rest keep their old answers.

## The listener panel

Press Ctrl+L for a prompt that can see and change the patch on show. Enter runs the line,
or starts a new one if a bracket is still open. The up arrow brings back earlier ones.

```scheme
(boxes)                                 ; (clock-1 life-1)
(value 'life-1 'cells)                  ; the latest grid
(set 'life-1 'size 32)
(connect 'clock-1 (add-box 'counter) 'reset)  ; or just (connect 'from 'to)
(send 'life-1 'go)
```

Also `wires`, `disconnect`, `remove-box`, `rename` and `move`. A box inside a patch is
`'patch-1/life-2`. Changes are made when the line finishes, as one undo step. If any of
them can't be made, none are.

**Everything explains itself**, here and in notebooks: `(help)`, `(describe 'life)`,
`(describe 'life-1)`, `(describe 'emit)`, `(apropos "grid")`, `(source 'life)`. Your own
boxes join in if you describe them, as below. Guile's own functions are covered too.

## Writing a box in Scheme

Save this as `library/transpose.scm`, and `transpose` appears in the "add box" menu:

```scheme
(box
  (doc "Moves a note up or down.")
  (in note number "the note to move")
  (in amount number 12 "how far, in semitones")    ; 12 until something is connected
  (out result number "the moved note")
  (on note (emit result (+ note amount))))
```

Edit it in any editor. When you save, every running copy changes at once and keeps
its state and wires. If there's a mistake, the box says what and on which line, and
the last working version carries on.

**What goes inside `(box ...)`**

- `(doc "words")`: what the box does. Inputs, outputs and settings can also end with a
  description. (For a `text` input, give a start value first, so it's clear which is
  which.)
- `(in name type)` or `(in name type start-value)`: an input. Its name is a variable
  holding the latest value (`#f` if nothing has arrived and there's no start value).
- `(out name type)`: an output. Add `event` or `value` on the end to declare which it
  sends (see below); otherwise it follows whatever ran the box.
- Types: `any`, `bang`, `number`, `text`, `list`, `grid`, `drawing`. Use `any` for
  everything else, such as procedures.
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
- Drawing: see below.
- `(clamp value low high)`, and everything in Guile, including its list library
  (SRFI-1) and pattern matching. `(display x)` prints to the terminal.

**Drawing**

In the style of Processing, phosphor and luaplot. Try `patches/drawing.glider`.

```scheme
(draw 300 300
  (lambda (w h)
    (translate (/ w 2) (/ h 2))
    (rotate (deg 45))
    (fill (hsv 0.6 0.5 1))
    (rect -50 -50 100 100)))
```

A drawing is a value like any other. In a notebook it appears under the cell, and it can
go down a wire: a `view` shows it, or another box can `stamp` it into a drawing of its own
(see `library/kaleidoscope.scm`). The size is 200 by 200 if you leave it out. `(face ...)`
in a Scheme box uses the same commands, without the `draw`.

- Moving about: `push`, `pop`, `translate`, `rotate`, `scale`, `reset-matrix`. `push`
  remembers the colours and line thickness as well.
- Shapes: `point`, `line`, `rect`, `rounded-rect`, `circle`, `ellipse`, `arc`,
  `polyline`, `polygon`, `regular-polygon`, `bezier`, `quad-bezier`, `curve`, and
  `begin-shape`, `vertex`, `end-shape`. Anywhere that takes x and y also takes a point,
  such as `'(10 20)`.
- Also: `(text "hi" x y [size])`, `text-size`, `text-align`, `(draw-grid g x y w h)`,
  `(stamp drawing [x y])`.
- Colours: `fill`, `no-fill`, `stroke`, `no-stroke`, `stroke-weight`, `background`. A
  colour is `ink`, `grey` or `paper`, which follow dark mode, or `(rgb r g b [a])` or
  `(hsv h s v [a])`, with every part from 0 to 1.
- Helpers: `lerp`, `remap`, `dist`, `clamp`, `pi`, `tau`.
- **Saving as SVG**: right-click a box that's showing or sending a drawing, or click a
  drawing in a notebook to inspect it. Files go in `drawings/` unless you type somewhere
  else. Or in Scheme: `(save-svg drawing "flower.svg")`. Curves are saved as real curves.
  Ink is always dark in a file, even in dark mode, and the background is clear unless you
  use `background`.
- **Angles are in radians**, as in Processing, phosphor and Scheme's own `sin`. luaplot's
  are in degrees: use `(rotate (deg 45))`.

**Good to know**

- Whole numbers arrive as exact integers, so `(vector-ref v n)` just works.
- A box that runs for more than a second is stopped, and stays stopped until you save
  the file or choose "restart".
- Port names are saved in patch files, so reordering ports is safe, but renaming one
  drops its wires.
- Scheme boxes are ordinary programs and can do anything you can. Only put `.scm` files
  you trust in `library/`. Opening a patch only runs boxes that are in there. Scheme in
  its notebooks waits until you press Run.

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
6. `scheme/listener.scm`, `src/listener.cpp`, `src/notebook.cpp`, `src/syntax.cpp` - typing
   Scheme, and explaining things
7. `src/patch.cpp` - patches inside patches
8. `src/document.cpp` - files, the library and undo
9. `src/commands.cpp` - how the listener panel changes the patch
10. `src/canvas.cpp`, `src/app.cpp`, `src/inspector.cpp` - drawing and the mouse
11. `src/audio.cpp` - the sound engine: two threads, and how they talk. `src/synth.cpp` -
    the sound boxes; add your own here. `src/sound.cpp` - the speakers
12. `src/theme.cpp` - all colours and fonts; the look follows the BuddhaBox
   patch editor

## Plan

1. Canvas, box API, patches, saving (done)
2. Events, exact timing, undo, forgiving loading (done)
3. Scheme boxes with Guile, plus one crude beep (done)
4. Notebooks, sticky notes, the listener panel, self-documentation (done)
5. Proper sound, built from the parts in the partials library (the engine, a first batch of
   boxes, and sounds written in Scheme are done). Next: more of partials, such as wavetables,
   resonators and chorus.
6. Drawing (the commands are done; the rest is below)
7. Whatever takes our fancy (camera, MIDI, talking to an Arduino over serial)

We began with s7 and changed to Guile 3.0: it was four times faster at Life written in
plain Scheme, and s7 couldn't interrupt some endless loops.

### Drawing

The commands are done (see "Drawing" above). Still to come:

- Noise and flow fields, as in luaplot.

## Outside code

Dear ImGui and partials are copied in (see `third_party/VERSIONS.txt`). SDL3 and Guile come from the
system's packages.

# Glider

A place for experimenting with computation, and for thinking by making things. A document is
an endless canvas of boxes: pages of notes and live Scheme, controls, pictures and sounds,
with wires between them. Any page can become a box, and everything is made without leaving
the canvas.

## Running it

    # Debian or Ubuntu
    sudo apt install g++ make libsdl3-dev guile-3.0-dev
    sudo apt install fonts-noto-core fonts-noto-mono fonts-urw-base35  # optional: the fonts it's designed for
    # macOS (needs the Xcode command line tools; it uses the fonts that come with the system)
    brew install sdl3 guile pkgconf

    make
    ./glider examples/automata.glider # rule 30, Life and Langton's ant, from one function
    ./glider examples/life.glider     # Life and a sequencer, playing notes
    ./glider examples/notebook.glider # tune an automaton from a notebook
    ./glider examples/sound.glider    # Life plays the strings, with drums and a drone
    ./glider examples/waves.glider    # morph between waveforms and compare harmonics
    ./glider examples/samples.glider  # build, record and play buffers
    ./glider examples/effects.glider  # pitch shifting, sample-rate reduction and a kick controlling a compressor
    ./glider examples/listen.glider   # a sound drives a level display and a hit counter
    ./glider examples/rain.glider     # random drops ring a changing body, with a pulsing bass
    ./glider examples/drawing.glider  # shapes, and a kaleidoscope
    ./glider examples/instruments.glider # a sequencer, a synth and an effect, written in the document
    ./glider examples/fourier.glider  # draw a spectrum, and see and hear the wave it makes
    ./glider examples/garden.glider   # the columns of Life become overtones
    ./glider examples/attractor.glider # a strange attractor, drawn one dot at a time
    ./glider examples/flow.glider     # leaves in the wind: a flow field made from noise
    ./glider examples/island.glider   # five notebooks make one world: land, weather, life, a map and a song
    ./glider examples/trace.glider    # follow values down the wires, one step at a time
    ./glider examples/data.glider     # draw a line and soften it, or collect a trail of values
    ./glider examples/drone.glider    # a whole instrument on one page, with nothing but sliders
    ./glider examples/listener.glider # change a patch by typing, from the listener panel
    ./glider examples/demo.glider     # a few small patches to begin with
    make test
    make docs                         # write these pages as HTML: open docs/index.html

Run it from this folder, as paths are relative to where you start it.

## Using the canvas

On a Mac, read Ctrl below as Cmd. The exception is the Emacs editing keys in text fields,
which stay on Ctrl, with Option for Alt.

- Add a box: double-click or right-click empty space, type a name, press Enter.
- Connect: drag from one port to another. Outputs are at the bottom.
- Choose several boxes: hold Shift and drag round them, or Shift+click each one. Ctrl+A is
  all of them, and Escape or a click on empty space is none.
- Ctrl+Shift+D duplicates the selection. Ctrl+C copies it and Ctrl+V pastes at the
  pointer, even after opening another document in Glider. Only wires between chosen
  boxes come along. References in Scheme text and relative file paths stay as written.
- Ctrl+G puts the selection in a group. Wires crossing its boundary get ports.
  Leave the current group's ports, parameters and displayed face outside the selection.
- Drop an unconnected box by its title onto a wire, or double-click a wire and add
  a box. Glider uses the first compatible input and output. If either is missing,
  the original wire stays in place.
- Right-click a selection to align left or top, or distribute three or more boxes
  with equal gaps. Add a `region` for a named background. Right-click its title for
  colour, drag its corner to resize. Boxes over it move independently.
- Ctrl+F finds a box by name or type on this canvas. Home fits the canvas and
  Shift+Home fits the selection, within the usual zoom limits.
- Move boxes: drag by the title, or by any empty part. If several are chosen, they all move.
- Move the view: drag empty space, drag with the middle button, or turn the wheel (with
  Shift for sideways).
- Zoom the canvas: Ctrl and the wheel.
- Anything long in a `notebook` or `view` scrolls when the mouse is over it.
- Drag the bottom right corner of a `notebook`, `note`, `view`, `waveform` or `scope` to resize it. Double-click
  the corner to let it choose its own height again.
- Delete: choose some boxes or a wire, press Delete.
- Open a group, a notebook or a library box: double-click its title.
- Box menu (right-click a box): rename, inspect its values, delete, save to library,
  detach, show on parent, restart (library boxes), folded and run all
  (notebooks). Some boxes keep a few settings there too, such as the options of a `menu`.
- The Picture button saves the whole canvas as a PNG file in `pictures/`, including
  whatever is off the screen. So does `./glider --picture file.png document.glider`.
- Rest the mouse on a port or a box's title to see what it's for and its latest value.
- Ctrl+N, Ctrl+O, Ctrl+S: new, open, save.
- Ctrl+Z, Ctrl+Shift+Z (or Ctrl+Y): undo, redo.
- Ctrl and + or -, or the + and - buttons: make the whole interface bigger or smaller
  (remembered). Ctrl+0: normal size.
- F1, or the Help button: everything there is, to browse and search.
- Ctrl+L, or the Listener button: show or hide the listener panel.
- Ctrl+D, or the Dark button: switch between light and dark (remembered).

## Inspecting a running patch

Open `examples/trace.glider` to try the two counters side by side.

**Rest the pointer on a wire** to see its source and destination, including the
source inside a group. Numbers show a short history. Events show recent times in
document seconds, newest first. A list of numbers, a grid or the first channel
of a buffer has a small preview. A signal wire shows a live 256-sample scope.

For an ordinary output the tooltip shows its latest value and the wave that
produced it. When inputs arrived for that computation, it lists their sources
and any numbers or bangs they carried. This records delivery, including through
group boundaries. It cannot tell which inputs a Scheme expression actually used.
**Ctrl+click** an ordinary wire to keep the value open in the inspector.
The last 64 observations per output are kept in memory. Saving the document
leaves the trace behind.

**Pause** or **F6** stops ordinary computation. The extra row shows document
time and the number of waves processed. A wave delivers pending values, runs
the boxes they reach and holds feedback over until the next wave.

- **Wave** or **F7** processes pending controls, listener sends and feedback
  once without advancing time. With nothing pending it does nothing.
- **Event** or **F8** processes pending controls first if there are any.
  Otherwise it jumps to the next scheduled time. All boxes due together run
  in one wave, preserving simultaneous events.
- **Advance** runs everything due in an interval of 1 to 1000 milliseconds.
  Drag the millisecond value to change it.
- **Resume** or **F6** continues from the current document time.

Audio keeps running while paused. Readings from audio converters during the
pause are discarded so they won't play back as a burst on resume. You can
still edit the canvas and explicitly run Scheme. Opening or creating a document
starts it unpaused.

## Boxes so far

- Controls: `button`, `toggle`, `number`, `slider`, `knob`, `pad` (two sliders in a square),
  `menu`, `keyboard` (piano keys). Each also has an input that moves it
  (except `keyboard`), and is saved as you left it
- Time: `clock`, `counter`
- Data: `history`, `plot`, `curve`
- Values: `add`, `mtof` (turns a MIDI note number into a pitch in Hz), `noise` (a random
  grid), `view`
- `notebook`, `note`: pages of Scheme and text (see below)
- Sound (see below):
  - sources: `osc`, `pluck`, `kick`, `snare`, `hihat`, `chaos`, `envelope`,
    `dust`, `particle`, `wander`, `hold`, `slope`, `wavetable`, `harmonic`, and
    `play` for sounds written in Scheme
  - samples: `buffer`, `sample`, `read`, `write`, `waveform`
  - effects: `filter`, `clip`, `delay`, `reverb`, `resonator`, `fold`, `lpg`, `chorus`, `samplehold`,
    `compressor`, `shift`, `decimate`
  - mixing and sums: `gain` (volume), `sum`, `difference`, `mix`, `pan`, `crossfade`, `scale`, `limit`,
    `smooth`
  - listening: `speaker`, `recorder`, `scope`, `follow`, `onset`, `snapshot`, `edge`
- `beep`: plays a MIDI note number (60 is middle C), with nothing to set up
- `group`: a box made of boxes
- `in`, `out`, `param`: used inside a group to make its ports and settings
- Library, written in Scheme: `life`, `scan` (plays a grid), `sequencer`,
  `kaleidoscope`, `acid` (a bass synth), `wah` (an effect)

## Working with data

Open `examples/data.glider` and press **Run**. Draw across the curve, then try
changing the smoothing radius in the notebook. Move the slider on the right to
compare a drawn line with a trace collected over time.

- `history` collects the latest numbers and sends a list, oldest first. Right-click
  to set **length** (1 to 16384, initially 128). Click **clear** or send a bang to
  the second input to start again. The history starts empty each time you open a file.
- `plot` fits a list of finite numbers to its height. Rest the pointer over it to
  read a sample's index and value. For dense data it draws the minimum and maximum
  in each column so short peaks remain visible.
- `curve` sends a list when loaded, edited or triggered. Drag across it to draw
  between −1 and 1. A new curve has 64 points. Right-click and edit **points**
  to specify another sequence, e.g. `0 1 0 -1 0` (up to 4096 values). The points
  are saved in the document. One drag is one undo step.

Drag the corner of a plot or curve to resize it. Both work with ordinary numbers
on the canvas. For a continuous audio signal use `scope`.

### Sequences in Scheme

These operations take lists or vectors and leave the original alone. Sequence
results keep the input form. On a wire a Scheme vector travels as a list.

```scheme
(interpolate #(0 10 20) 1.5)     ; 15.0, at a fractional index
(resample '(0 2 0) 5)            ; (0 1 2 1 0)
(normalize '(-4 2 0))            ; (-1 1/2 0)
(smooth '(0 6 0) 1)              ; (3 2 3)
(rotate-data #(1 2 3) -1)        ; #(3 1 2)
```

Interpolation clamps at the ends. Resampling uses linear interpolation between
the first and last points. Use it for shapes and tables. It does no anti-alias
filtering. Normalization sets the peak magnitude to 1 or an optional target.
Smoothing averages a sample with its neighbours within the given radius.

Use `(grid-row g y)` or `(grid-column g x)` to get a list, with the same wrapping
as `grid-ref`. To work on a buffer, copy a channel to a vector. Channel 0 is the
default. Keep the original rate when putting the result back into a mono buffer.

```scheme
(vector->buffer (normalize (buffer->vector b 0) 0.8)
                #:rate (buffer-rate b))
```

## Sound

Try `examples/sound.glider`. The smallest document that makes a noise is `osc` into `speaker`.

- It works like a modular synthesizer. **Thick wires carry sound**, which flows all the
  time; the thin ones carry numbers and bangs, which arrive now and then. One thick wire is
  one channel, so stereo takes two. A `speaker`, `chorus` or `reverb` with only one side plugged in
  uses it for both.
- **Sound ports take numbers and bangs too.** A number turns the knob of the same name, so
  a `slider` can drive a filter. A sound is *added* to the knob: a slow `osc`, made bigger
  with a `gain`, moves a filter's cutoff up and down around where you've set it. The one
  exception is the second input of `gain`, which multiplies.
- **Pitches are in Hz.** For note numbers use the `mtof` box, or `(mtof 60)` in Scheme.
  `ftom` goes the other way.
- `pluck` plays a note for each number that arrives, and up to eight can ring together, so
  a chord works. The others play one note at a time.
- For a synth voice: `osc` into `gain` into `speaker`, with an `envelope` plugged into the
  second input of `gain`. Send the envelope a bang for a quick note, or 1 to hold and 0 to let go.
- Several wires into one port are added together. Loops are fine, with a delay of 64
  samples (about 1.3 ms) each time round.
- What you do by hand, such as pressing a button or turning a knob, is heard straight away.
  Anything triggered by a clock is always heard the same moment later (usually 27 ms), which
  is what keeps the rhythm exact.
- Plugging and unplugging fades over 10 ms, so it doesn't click.
- Set `gain` to 0.5 to halve a signal. `scale` stretches -1 to 1 into any
  range, so a slow `osc` can sweep a filter from 200 to 2000. `smooth` turns jumps into
  slides. `pan` and `crossfade` can be moved by a signal too.
- **To record**, wire the same things to a `recorder` as to the `speaker` and press its
  button. Each recording is a new WAV file in `recordings/`. It keeps the sound exactly, as
  32-bit floats, before the limiter. Its `record` input takes 1 to start and 0 to stop, so a
  `toggle` or a clock can do it. It carries on if the window is hidden.
- Sound can go in and out of groups. A limiter protects your ears if things get too loud.
- Older documents using `*~`, `+~`, `-~` and `synth` open as `gain`, `sum`, `difference` and `play`.

### Things that ring

Try `examples/rain.glider`. Follow the three sounds down the page.

- On the left, `dust` sends random clicks into a `resonator`. Turn **structure** slowly
  from 0 to 1 to hear bells, strings and metal plates. Try a drum in place of the dust.
  The `wander` above it glides between random values. Here it moves the brightness.
- In the middle, `particle` makes its own pings. Set **spread** to 0 to hear one pitch,
  then try 12 to scatter the pings up to an octave above and below it.
- On the right, `fold` bends a sine wave back on itself. The `hold` changes the amount
  in random steps. A clock strikes the low-pass gate (`lpg`) so the bass gets quieter
  and darker after each beat. Try turning up **decay** to let the notes run together.

All three feed a single `chorus`. Its two outputs carry slightly different copies of the
sound. Turn **amount** down to 0 to hear the original.

### Listening to sound

Open `examples/listen.glider`. Each time `slope` reaches its peak, `samplehold` takes
a pitch control value from `wander` and the low-pass gate lets a note through.
Change the rate of `slope` to change the tempo.

The two branches below the gate listen to the result.

- `follow` sends two signals, level and brightness. Here `snapshot` reads the level
  30 times a second and sends ordinary numbers to `view`. Try the brightness output
  instead, or use the number to control a drawing in a notebook. If several readings
  arrive between frames, only the latest goes out.
- `onset` sends a short pulse when it hears an attack. `edge` turns each pulse into
  a bang and `counter` counts them. It counts what the detector hears, so very soft
  attacks or notes close together may go uncounted. Try wiring the peak of `slope`
  straight to `edge` to count the triggers instead.

Use `edge` with any signal. It fires above **threshold** and waits for the signal to
fall by **gap** below that threshold before firing again. Hits between frames keep
their individual times. As with clocks, Glider skips old hits after a long pause.

The **mode** of `slope` can be `loop` for modulation, `audio` for a pitched wave,
`ad` for a single rise and fall or `ar` to sustain until released. Its other two
outputs are gates for the ends of the rise and fall. Use `samplehold` to keep a
signal steady between triggers, or `hold` to generate random steps at a fixed rate.

### Sound as data

Open `examples/waves.glider` and press **Run**. Move **morph** to blend between
the two cycles drawn on the left. The other notebook sets the strengths of six
harmonics. Change a number and press Shift+Enter, then use **position** on
`crossfade` to compare the two sounds.

- `wavetable` repeats a cycle at **freq** Hz. A list of numbers is one cycle.
  A list of equal-length lists gives several cycles, one per channel. **morph**
  goes from the first at 0 to the last at 1. Each cycle is centred and normalised.
- `harmonic` adds up to 32 harmonics. The first weight controls **freq**, the next
  controls twice that frequency and so on. Try `(harmonic~ 220 '(0.6 0 0.2))`
  in a notebook connected to `play`.

Open `examples/samples.glider` and press **Run**. The notebook makes a bell one
sample at a time. Try **speed** at 0.5 and -1. Press **Record** on `write` to
replace the bell with one second of the oscillator on the right.

A buffer carries a sample rate and one or more channels. A frame is one sample
from each channel at the same instant. Frames and channels both start at zero.
A thin wire carries the whole buffer to as many boxes as you like.

- `buffer` accepts lists, buffers and WAV paths. To load a recording, enter its
  path in **file** and press **Load**. The other two outputs give the frame
  count and sample rate. Paths are relative to the folder Glider started in.
- `sample` plays a new buffer at its original pitch. Send a bang to **hit** to
  start again or choose **loop** to keep going. Negative speed plays backwards.
- `read` takes a frame number, including fractions. It interpolates between
  samples. Send a signal to **frame** to move through the buffer at any speed.
  The ends can clamp or wrap. Playback uses the first two channels, duplicating mono.
- `write` records a fixed length of sound into a new stereo buffer, up to 60 seconds.
  Send a bang or press **Record**. It sends the buffer when the take finishes.
  Takes live in memory. Use `recorder` to keep a WAV file on disk.
- `waveform` shows the first two channels over the whole duration. Drag its
  corner to resize it. Use `scope` for a live signal.

A saved document keeps the file path and notebook code. On reopening, the
file is loaded again and **Run** regenerates any computed buffers. WAV loading
accepts PCM and floating-point files up to 64 MiB. Buffers can have up to
64 channels. Use 2 to 1,048,576 frames per wavetable cycle.

In Scheme, try each expression in its own cell. Connect the notebook to
`play` and its outputs to `speaker`.

```scheme
(define cycle (buffer-build 256 (lambda (i) (sin (* tau (/ i 256))))))
(wavetable~ 220 cycle)
(sample~ cycle #:mode 'loop #:speed -1)
(read~ cycle (scale~ (slope~ 110) 0 255))
```

`(buffer '(0 1 0 -1) #:rate 8000)` constructs a short buffer directly.
`(load-wav "recordings/take.wav")` reads a file. Inspect it with
`buffer-length`, `buffer-rate`, `buffer-channels` and `buffer-ref`.
`(buffer-set cycle 0 0.5)` returns an edited copy. Use `buffer-build` for
a whole transformation, calling `buffer-ref` inside the function.

### Processing a sound

Open `examples/effects.glider`. A saw wave plays alongside a transposed copy.
The kick briefly turns both down. Try these changes one at a time.

- Move **position** on `crossfade` from 0 to 1 to hear the original and then the
  shifted voice. Set **semitones** on `shift` to 7 for a fifth, 12 for an octave
  up or -12 for an octave down. It keeps the tempo. **size** changes the length
  of the little overlapping pieces of sound, from 4 to 64 ms. Short pieces
  follow attacks more closely. Longer ones tend to sound smoother.
- Turn **rate** on `decimate` up to 48000 to hear the unchanged signal, then
  down to 2000 to hear high tones fold back into lower ones. The rest of the
  document still runs at 48000 Hz. For stepped modulation try
  `(decimate~ (wander~ 1) 6)`.
- Turn **level-2** on `mix` to 0. The kick goes quiet but its wire to the
  **sidechain** input of `compressor` still makes the saw dip on each beat.
  Watch the number in `view` to see how many dB it loses. Turn **ratio** to 1
  to stop the dips, or increase **release** to make them last longer.

Without a sidechain the compressor listens to its own input. **threshold** is
in dB relative to full scale. At a **ratio** of 4, each 4 dB above the threshold
becomes 1 dB. **attack** and **release** are in seconds. A soft **knee** eases
into compression. **makeup** adds gain in dB afterwards.

In Scheme, give both stereo channels the same sidechain to make them dip together.
Otherwise each channel follows its own level. This puts a kick and a sustained tone
in the same mix, with the kick controlling the tone.

```scheme
(let ((beat (kick~ (slope~ 2 #:out 'peak))))
  (+~ (*~ 0.4 beat)
      (compressor~ (*~ 0.25 (osc~ 165))
                   #:sidechain beat #:threshold -24 #:release 0.08)))
```

### Sounds written in Scheme

Try `examples/drone.glider`: a whole instrument on one page. Plug a notebook into `play`,
and that into a `speaker`. Then type a sound into a live cell:

```scheme
(define cutoff (slider 100 5000 800))   ; in one cell

(filter~ (osc~ 110) cutoff 0.5)         ; in a live one
```

- A sound is a **description**, and a value like any other. The `play` box compares each new
  one with the last and changes only what's different, so moving a slider never restarts it.
- The names end in `~`, as in Pure Data: `osc~`, `noise~`, `pluck~`, `kick~`, `snare~`,
  `hihat~`, `dust~`, `particle~`, `wander~`, `hold~`, `resonator~`, `fold~`, `lpg~`, `chorus~`,
  `harmonic~`, `wavetable~`, `sample~`, `read~`, `compressor~`, `shift~`, `decimate~`,
  `slope~`, `samplehold~`, `follow~`, `onset~`, `envelope~`, `filter~`, `clip~`, `limit~`, `delay~`, `reverb~`, `chaos~`.
  `(help filter~)` explains each one.
- Try `(chorus~ (resonator~ (dust~ 7) 220 #:bright (scale~ (wander~ 0.6) 0.4 0.8)))`
  for the left side of the rain example.
- To listen to a stereo input try `(follow~ in~ 'bright)`. To strike a drum at each
  peak try `(kick~ (slope~ 2 #:out 'peak))`. To get ordinary values or bangs, wire
  the output of `play` to a `snapshot` or `edge` box.
- The Scheme names for `sum`, `difference` and `gain` are `+~`, `-~` and `*~`.
  Adding mixes sounds. Anywhere that takes a
  number also takes a sound: `(osc~ (+~ 220 (*~ 5 (osc~ 6))))` is vibrato.
- `scale~`, `limit~`, `smooth~` and `crossfade~` are the same as the boxes.
- `(pan~ sound -1)` and `(stereo~ left right)` make stereo, and everything after that works
  on both sides.
- To play notes, send Hz to the `freq` of the `play` box, or 1 and 0 to its `gate`, and use
  `pitch~` and `envelope~`: `(*~ (osc~ pitch~) (envelope~))`.
- `in~` is whatever sound arrives at `play`, so a notebook can be an effect: `(reverb~ in~)`.
- With several controls in one cell, each is labelled with the name you `define`.

## Notebooks

A `notebook` box is a page of cells, some Scheme and some text. On the canvas it's a box
like any other. Double-click its title to open it as a full page in its own tab. Try
`examples/notebook.glider`.

- **Enter** starts a new line, **Shift+Enter** runs the cell. You can change any cell and
  run it again. An answer turns faint when it no longer matches its cell, or when you've moved
  a slider or run a cell that it depends on. A definition with no answer, such as
  `(define tempo (* 2 speed))`, says that it's out of date. Run it again, or make it live.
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
- **Links** in text: `[words](https://example.com)` opens your browser,
  `[words](other.glider)` opens another document from the same folder, and `[words](#life-1)`
  goes to a box. `[words](other.glider#life-1)` does both. Rest the mouse on one to see where
  it leads.
- **Images**: copy one and press **Ctrl+V** while writing. It's saved as a PNG file in a folder
  called `images` beside the document, and shown by a line of its own that says
  `![](images/name.png)`. You can write that yourself for any PNG. If you move a document,
  take its images too; **Save as...** does that for you.
- Glider isn't a browser: it never fetches anything from the web.
- **Live cells** (the filled ring) run whenever something arrives, or when something they
  use changes.
- **Controls** go under the cell: `(define speed (slider 1 20))`, `(toggle)`,
  `(choice '(a b c))`. Moving one runs its cell again, then the live cells that use it.
  They also work in the middle of something:
  `(let ((n (slider 1 40))) (make-grid n n 1))`.
- `(show 'life-1)` puts the working face of another box from the same canvas on the page.
- `in` is the latest value to arrive. Each cell's result goes to the output as it runs, or
  use `(emit out value)`, which can send several things at once, such as a chord.
  `(when test value)` sends nothing if the test fails.
- **Run all** forgets every definition and runs the page from the top. After a problem, only
  cells that define things carry on. It shows whether the page still works without things
  you've deleted.
- **To fold a cell** to one line, click its mark in the margin, and click the line to open it
  again. Its sliders, picture and answer stay in sight. **Fold all** makes an outline of the
  page. On the canvas, right-click a notebook and choose **folded** to see only its controls,
  like any other box. Right-click a mark for the cell's menu.
- Each notebook has its own private definitions.
- Any Scheme value can go down a wire, even a procedure. Connect a notebook to the `rule`
  input of `life` and run `(lambda (alive n) (if (= n 2) 1 0))`.
- **Right-click a notebook or note** on the canvas to choose its paper: white, yellow,
  green, pink or blue.
- **Escape** stops editing, and keeps what you've written.
- Many of Emacs's keys work too: see "Keys for writing" below.
- Opening a document never runs the Scheme inside it until you press **Run**. Then
  definitions, live cells and cells with controls run, but the rest keep their old answers.

### A notebook is a box

It starts with a plain `in` and `out`, but it can have ports of its own, and anything else
that a box can have. Put these in a notebook, in one cell or several:

```scheme
(in note number "the note to move")
(out result number "the moved note")
```
```scheme
(define amount (slider -24 24 12))
```
```scheme
(on note (emit result (+ note amount)))
```

Now it's a box that moves notes up or down. It can also have knobs, a face to click on, and
sound. "Writing a box in Scheme", below, has all the words. Try `examples/instruments.glider`,
where a sequencer, a synth and an effect are all written on the canvas.

- Every cell can use the names declared in the others: try `(list note amount)` in a new
  one, or `(emit result 60)`.
- Running a cell replaces only what that cell said. The sound, the state and the wires carry
  on. After a mistake, the cell says what's wrong, and the last version that worked carries on.
- A name can only be declared in one cell.
- `(on ...)`, `(face ...)` and `(sound ...)` always see the latest value of a slider. A
  **live** cell also runs when an input or setting that it uses changes.
- The plain `in` goes when you declare an input, and `out` when you declare an output.
- **Save to library**, in its menu, puts it in the "add box" menu for every document. The file
  gets the page's declarations and definitions, with its text as comments. There are no
  sliders in the library, so each becomes a setting. Tick boxes and menus stay as they are now.
- The other way round, **detach from library** turns a library box into a notebook, with its
  code in the document.

## Keys for writing

A useful few of Emacs's keys work in notebook cells, in library code and in the listener.

**Moving**

- **Ctrl+F**, **Ctrl+B**: forward or back a letter. **Alt+F**, **Alt+B**: a word.
- **Ctrl+N**, **Ctrl+P**: next or previous line, and on into the next cell. In the listener,
  later or earlier lines.
- **Ctrl+A**, **Ctrl+E**: the start or end of the line.
- **Alt+<**, **Alt+>**: the start or end of the cell.
- **Ctrl+Alt+F**, **Ctrl+Alt+B**: over a whole expression, such as everything from a bracket
  to its partner. In a text cell, these go by words.

**Cutting and putting back**

- **Ctrl+D**: delete a letter. This isn't kept, but everything below is.
- **Ctrl+K**: cut to the end of the line, or if you're there already, join the next one on.
- **Alt+D**, **Alt+Backspace**: cut the next or previous word.
- **Ctrl+Alt+K**: cut the next expression.
- **Ctrl+Y**: put back what you last cut or copied, here or in any other program.
- **Alt+Y**, straight after Ctrl+Y: swap it for the one before, and so on.
- Several cuts in a row are put back as one piece.

**Selecting**

- **Ctrl+Space**: from here on, moving selects. **Ctrl+G**: never mind.
- **Ctrl+Alt+Space**: select the next expression. Press it again for one more.
- **Ctrl+W**, **Alt+W**: cut or copy what's selected. As in most programs, typing replaces it.

**Ctrl+/** is undo, as is Ctrl+Z. Redo is Ctrl+Shift+Z.

While you're writing, Ctrl+A, Ctrl+N, Ctrl+D and Ctrl+Y do the above. Press Escape, and they're
back to choosing every box, starting a new document, going dark, and redo.

## The listener panel

Press Ctrl+L for a prompt that can see and change the canvas on show. Enter runs the line,
or starts a new one if a bracket is still open. The up arrow brings back earlier ones.

```scheme
(boxes)                                 ; (clock-1 life-1)
(value 'life-1 'cells)                  ; the latest grid
(set 'life-1 'size 32)
(connect 'clock-1 (add-box 'counter) 'reset)  ; or just (connect 'from 'to)
(send 'life-1 'go)
```

Also `wires`, `disconnect`, `remove-box`, `rename` and `move`. A box inside a group is
`'group-1/life-2`. Changes are made when the line finishes, as one undo step. If any of
them can't be made, none are.

**Everything explains itself**, here and in notebooks:

- **As you type**, the line along the bottom of the window shows how to call whatever you're
  in the middle of, with the input you've got to in bold.
- **Rest the mouse on a word** of Scheme to see what it means. That goes for your own
  functions and sliders too, once their cell has run.
- **F1** opens Help. If you're typing or pointing at something, it goes straight there.
- Or ask in Scheme: `(help)`, `(describe 'life)`, `(describe 'life-1)`, `(describe 'emit)`,
  `(apropos "grid")`, `(source 'life)`.

Your own boxes join in if you describe them: see "Writing a box in Scheme". Guile's own functions are covered too.
The guides in the Help window, and in the HTML docs, are chapters of `README.md`.

## Writing a box in Scheme

The code can be in a notebook, as above, or in the library, which is a folder of files:
`library/transpose.scm` is a box called `transpose`. It's the same language in both.

**Double-click the title** of a library box to see and change its code. Shift+Enter (or
Ctrl+S) saves it, and every running copy changes at once, keeping its state and wires. If
there's a mistake, the page says what and on which line, and the last working version carries
on. Any other editor will do as well: Glider notices when a file changes.

```scheme
(doc "Moves a note up or down.")
(in note number "the note to move")
(setting amount 12 "how far, in semitones")
(out result number "the moved note")
(on note (emit result (+ note amount)))
```

**What you can say**

- `(doc "words")`: what the box does. Inputs, outputs and settings can also end with a
  description. (For a `text` input, give a start value first, so it's clear which is
  which.)
- `(in name type)` or `(in name type start-value)`: an input. Its name is a variable
  holding the latest value (`#f` if nothing has arrived and there's no start value).
- `(out name type)`: an output. Add `event` or `value` on the end to declare which it
  sends (see below); otherwise it follows whatever ran the box.
- Types: `any`, `bang`, `number`, `text`, `list`, `grid`, `drawing`, `signal` (sound, see
  below). Use `any` for
  everything else, such as procedures.
- `(setting name start-value)`: a number or text, editable on the box and saved with
  the document. Add `hidden` to save it without showing it.
- `(state name start-value)`: a private variable. It survives edits to the code, but
  is not saved with the document. (In a notebook, changing this line itself starts it afresh, and
  so does Run all.) Change it with `(set! name value)`.
- `(define ...)`: helpers, which can use all of the above.
- `(on name ...)` or `(on (name name) ...)`: do this when that input or setting
  changes. `(on-input ...)`: do this when any input arrives. An input nobody is waiting
  for is just stored, and gets a grey ring. (In a notebook, live cells wait for those they use.)
- `(on-start ...)`: when the box is created, opened or restarted (not on reload).
- `(on-wake ...)`: when a time asked for with `wake-in` or `wake-at` comes round.
- `(on-press (x y) ...)`, `(on-drag (x y) ...)`, `(on-release (x y) ...)`: the mouse, on
  the box's face. These may set a setting, which is then saved.
- `(face width height ...)`: draw the inside of the box. It is redrawn after the box
  runs.

Every name must be different: an input and an output can't both be `cells`.

**Boxes that make sound**

```scheme
(doc "A siren.")
(in speed signal 0.5 "how fast it wails")     ; the start value gives it a knob
(out out signal "the sound")
(setting shape "saw" "saw, square, sine...")
(sound out (osc~ (scale~ (osc~ speed) 400 900) #:shape (string->symbol shape)))
```

- `(sound output what-to-play)`, or `(sound (left right) what-to-play)` for stereo. It
  describes the sound, in the language above, and is worked out again whenever an input or a
  setting changes. Only what's different changes, so you can edit the file while it plays.
- `(in name signal)` is a sound arriving. Numbers and bangs can be sent there as well, and
  don't trouble Scheme. Give one to an `envelope~`, `pluck~` or drum and it plays a note for
  each number that arrives.
- `(emit output sound)` works too, if you'd rather decide when.
- `acid`, in the library, is an instrument, and `wah` an effect. `examples/instruments.glider`
  has both on the canvas.

**What you can call**

- `(emit output value)`, or `(emit output)` for a bang.
- `(now)`, `(wake-in seconds)`, `(wake-at time)`: exact times, good for rhythm.
- Grids: `(make-grid w h)`, `(grid-build w h (lambda (x y) ...))`, `(grid-ref g x y)`,
  `(grid-set! g x y v)`, `(grid-copy g)`, `(neighbours g x y)` (sum of the eight around it),
  `grid-width`, `grid-height`, `grid-cells`, `(rows->grid rows)`, `(grid->rows g)`. A cell can
  hold anything, and edges wrap round. When drawn, 0 and `#f` are clear, fractions up to 1 are
  shades of grey, and anything else is solid.
- Automata: `evolve` and `iterate`. See below.
- Drawing: see below.
- `(clamp value low high)`, and everything in Guile, including its list library
  (SRFI-1) and pattern matching. `(display x)` prints to the terminal.

**Automata, and anything else that goes step by step**

Try `examples/automata.glider`, which makes all 256 of Wolfram's rules, Life and Langton's
ant.

- `(evolve world view rule)` is one generation. The world is a list, a vector or a grid.
  The view is a list of the cells that each one sees, as steps away from itself. The rule is
  given what's in them, in the same order, and says what the cell becomes.

  ```scheme
  (evolve '(0 0 1 0 0) '(-1 1)                 ; each sees left and right
    (lambda (left right) (if (= left right) 0 1)))
  ; (0 1 0 1 0)
  ```
- In a grid the steps are `(across down)`. `around` is the cell itself and the eight around it.
- The edges wrap round. Add `#:edge 0` to have a 0 outside instead, or anything you like.
- `(iterate step start n)` is a list: `start`, then what `step` makes of it, then what it makes
  of that, `n` times. It works on anything. `(rows->grid (iterate ...))` is a picture of the
  history of a row, and `(last (iterate ...))` is just the end.
- A rule that names its neighbours, `(lambda (me a b c d e f g h) ...)`, runs about twice as
  fast as `(lambda (me . others) (apply + others))`.

**Drawing**

In the style of Processing, phosphor and luaplot. Try `examples/drawing.glider`.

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
- **Smooth randomness**: `(noise x y)` or `(noise x y z)` is between 0 and 1, and nearby
  points get similar values. Move in small steps, such as `(noise (* 0.02 x) (* 0.02 y))`.
  It never changes from one run to the next. Try `examples/flow.glider`, which turns it into
  a wind. (For the hiss, see `noise~`.)
- **Saving as SVG**: right-click a box that's showing or sending a drawing, or click a
  drawing in a notebook to inspect it. Files go in `drawings/` unless you type somewhere
  else. Or in Scheme: `(save-svg drawing "flower.svg")`. Curves are saved as real curves.
  Ink is always dark in a file, even in dark mode, and the background is clear unless you
  use `background`.
- **Angles are in radians**, as in Processing, phosphor and Scheme's own `sin`. luaplot's
  are in degrees: use `(rotate (deg 45))`.

**Good to know**

- Library files used to have `(box ...)` round everything. Those still work.
- Whole numbers arrive as exact integers, so `(vector-ref v n)` just works.
- A box that runs for more than a second is stopped, and stays stopped until you save
  the file or choose "restart".
- Port names are saved in the files, so reordering ports is safe, but renaming one
  drops its wires.
- Scheme boxes are ordinary programs and can do anything you can. Only put `.scm` files
  you trust in `library/`. Opening a document only runs boxes that are in there. Scheme in
  its notebooks waits until you press Run.

## If Glider stops suddenly

While something is unsaved, Glider keeps a spare copy of it, brought up to date every five
seconds. If Glider crashes or the power goes, the next time it starts it offers you each copy:

- **Recover** opens it, still unsaved. Your own file isn't touched until you save. The Scheme
  in it waits for **Run** as usual, so if that's what caused the trouble you can mend it first.
- **Discard** deletes the copy.
- **Ask me next time** leaves everything as it is.

The copy includes edits to library groups, library code that you hadn't saved, and images
pasted into a document that hasn't been saved anywhere yet. It's thrown away when you save, or
when you choose to discard your changes. Copies live in `.glider-recovery/`, beside the
program, with a folder for each Glider that's running.

This is only for accidents. It doesn't keep older versions of anything.

## How documents behave

- Any input runs a box, unless the box marks it "store only" (grey ring).
- A change that reaches a box by two routes runs it once.
- **Values and events.** With a value (a slider), only the latest matters. With an
  event (a bang, a note), every one matters: three notes sent at once make the
  next box run three times. An output can declare which it sends. If it doesn't,
  a box run by an event sends events, so a chord can pass through `add` and stay
  a chord. Cables from outputs that declare events are dotted.
- **Time.** Clock ticks happen at their exact due time, even several between two
  screen refreshes, and boxes are told that time. If the program is held up for
  more than a quarter of a second, everything pauses instead of racing to catch up.
- A loop is allowed; the value going round arrives at the next tick or frame.
- `in` and `out` ports are ordered left to right by their position.
- Editing a library group updates every open copy at once, but the library file is
  only written when you save.
- A file that mentions an unknown box or a missing library group still opens. A
  stand-in keeps its wires and details, so saving again loses nothing.
- Undo covers library groups too, and never restarts boxes that didn't change.
- A value changed through a face shown on the parent belongs to that copy only,
  and for library groups it is not saved.

## Reading the code, in order

1. `src/value.hpp` - what travels down wires
2. `src/box.hpp` - the box API
3. `src/boxes.cpp` - the built-in boxes; add your own here. `src/controls.cpp` - sliders and so on
4. `src/engine.cpp` - which box runs when: waves, events and time
5. `scheme/glider.scm`, `src/script.cpp` - the two halves of Scheme boxes
6. `scheme/listener.scm`, `src/listener.cpp`, `src/notebook.cpp`, `src/syntax.cpp` - typing
   Scheme, and explaining things. `src/emacs.cpp` - Emacs's keys. `src/help.cpp` - the help line, pop-ups and window
7. `src/group.cpp` - groups: boxes made of boxes
8. `src/document.cpp` - files, the library and undo. `src/recovery.cpp` - the spare copy of unsaved work
9. `src/commands.cpp` - how the listener panel changes the canvas
10. `src/canvas.cpp`, `src/app.cpp`, `src/inspector.cpp` - drawing and the mouse
11. `src/audio.cpp` - the sound engine: two threads, and how they talk. `src/synth.cpp` and
    `src/resonance.cpp` - the sound boxes. `src/analysis.cpp` - modulation and listening.
    `src/sampling.cpp` - tables, buffers, WAV input and sample playback.
    `src/effects.cpp` - compression, pitch shifting and sample-rate reduction.
    `src/player.cpp` - sounds described in Scheme. `src/recorder.cpp` - WAV files.
    `src/sound.cpp` - the speakers
12. `src/markdown.cpp`, `src/images.cpp` - text, links and pictures. `src/desktop.cpp` - the
    clipboard and your browser
13. `src/theme.cpp` - all colours and fonts; the look follows the BuddhaBox
   patch editor

## Plan

1. Canvas, box API, groups, saving (done)
2. Events, exact timing, undo, forgiving loading (done)
3. Scheme boxes with Guile, plus one crude beep (done)
4. Notebooks, sticky notes, the listener panel, self-documentation (done)
5. Proper sound, built from the parts in the partials library (the engine, a first batch of
   boxes, sounds written in Scheme and the four rounds of additions below are done).
6. Drawing (done)
7. Whatever takes our fancy. Next is probably reading sensors from an Arduino or other
   microcontroller over serial. No MIDI: this isn't for performing with.

We began with s7 and changed to Guile 3.0: it was four times faster at Life written in
plain Scheme, and s7 couldn't interrupt some endless loops.

### Next phases after the sound additions

- **Phase 5 · Canvas editing** — Group, duplicate and copy selections, insert boxes
  on wires, arrange boxes, find and frame selections, and label regions. Implemented.
- **Phase 6 · Working with data** — Sequence operations, grid rows and columns,
  buffer conversions, history, plots and editable curves. Implemented.
- **Phase 9 · Inspecting a running patch** — Hover over a wire to see recent numbers,
  event times, a small scope or a buffer or grid preview. Trace a value to its source.
  Pause ordinary computation and advance by time, event or propagation wave. Implemented.
- **Phase 10 · Annotated experiments** — Pair runnable patches with notebook notes
  that explain what to change and what to observe. Fourier editing, sonified Life,
  a strange attractor and a flow field. Specialised behaviours stay in Scheme. Implemented.

### Sound

Prefer parts that work in many documents. More specialised instruments and behaviours
can live in the library as groups or Scheme.

1. Excitation and resonance (done). Random impulses and modulation, particles, modal
   resonance, wavefolding, low-pass gates and stereo chorus.
2. Modulation and analysis (done). A slope generator, sample and hold, level and brightness following,
   onset detection, and ways to turn signals into ordinary values and events.
3. Sound as data (done). Wavetables, harmonic spectra, audio buffers, WAV loading, sample
   playback, reading and writing buffers, and viewing waveforms.
4. General effects (done). Compression, pitch shifting and sample-rate reduction.

## Outside code

Dear ImGui, partials and two files from stb, for PNG images, are copied in (see
`third_party/VERSIONS.txt`). SDL3 (3.2 or later) and Guile come from the system's packages.

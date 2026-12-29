Four small things to make, from one tone to a box of your own. Each takes a minute or two.

### Build it

Glider runs on Linux. From its folder:

```
sudo apt install g++ make libsdl3-dev guile-3.0-dev
make
./glider
```

It looks best with the fonts it was designed for. Without them it uses DejaVu, and some letters don't line up as well:

```
sudo apt install fonts-noto-core fonts-noto-mono fonts-urw-base35
```

You get an empty canvas. Press **New** at the top whenever you want another.

### 1. Make a sound

Double-click anywhere empty, type `osc` and press Enter. Do it again below for a `speaker`. Now drag from the circle at the bottom of `osc` to the first circle at the top of `speaker`.

![An osc wired to a speaker](pictures/step1.png)

That's a whole document. Circles along the top of a box are its inputs, and those along the bottom are its outputs. Change **freq** to move the pitch, or type `saw` for **shape**. The thick wire is carrying sound.

### 2. Let a page play it

Delete the `osc`: click it and press Delete. Add a `clock`, a `notebook` and a `pluck`, and wire them down the page as below. Set **seconds** on the clock to 0.25.

![A clock, a notebook, a pluck and a speaker](pictures/step2.png)

A notebook is a page of Scheme. Type this into its first cell and press **Shift+Enter** to run it:

```scheme
(define root (slider 33 57 45 1))
```

A slider appears under the cell. This goes in the next one:

```scheme
(mtof (+ root (list-ref '(0 3 7 10 12) (random 5))))
```

Click the ring beside that cell and choose **live**. The ring fills in, and now the cell runs every time the clock ticks. It picks one of five notes, and `mtof` turns a note number into a pitch in Hz. Move the slider while it plays.

### 3. Draw something

Pictures work the same way. In a new notebook, make one cell for the slider:

```scheme
(define petals (slider 3 24 9 1))
```

and a live one for the flower:

```scheme
(draw 240 240
  (lambda (w h)
    (translate (/ w 2) (/ h 2))
    (do ((i 0 (+ i 1))) ((= i petals))
      (push)
      (rotate (* tau (/ i petals)))
      (fill (hsv (/ i petals) 0.4 1))
      (ellipse 60 0 50 18)
      (pop))))
```

![A notebook that draws a flower, wired to a view](pictures/step3.png)

A drawing is a value, like a number. It appears under its cell, and it goes down the wire to a `view`.

### 4. Turn a page into a box

So far these pages have had a plain `in` and `out`. Give one some ports of its own, a cell at a time:

```scheme
(in note number "the note to move")
(out result number "the moved note")
```

```scheme
(define amount (slider -24 24 12 1))
```

```scheme
(on note (emit result (+ note amount)))
```

![A number, a notebook that adds 12 to it, and a view](pictures/step4.png)

Now it's a box that moves notes up or down. Right-click it, choose **Save to library**, and it joins the "add box" menu for every document.

### 5. Ask it things

- Rest the mouse on any port, wire or word of Scheme to see what it is.
- Press **F1** for Help, which has everything in the two reference pages here.
- Open an example, press **Run**, and change something. Undo is Ctrl+Z.

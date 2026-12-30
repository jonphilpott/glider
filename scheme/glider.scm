;;; glider.scm - the Scheme half of Scheme boxes.
;;;
;;; This file has two audiences:
;;;   1. People writing boxes, who use `box`, `emit`, `wake-in`, `rect` and so on.
;;;      The README lists them all, and so does typing (help) in a listener.
;;;   2. src/script.cpp, which calls the `glider-...` procedures at the bottom.
;;;
;;; Its companion, listener.scm, is for typing Scheme while a document runs.
;;;
;;; HOW THE TWO HALVES TALK. A box makes a note of what it wants ("emit
;;; this", "wake me then") and hands the list back when it has finished.
;;; A Scheme error can jump straight over C++ destructors. The native WAV
;;; reader gives its temporary buffer to Guile's unwinder for this reason.

(define-module (glider)
  #:use-module (rnrs bytevectors)
  #:use-module (srfi srfi-1)
  #:use-module (srfi srfi-4)            ; f64vectors: plain numbers, tightly packed
  #:use-module (srfi srfi-9)
  #:use-module (srfi srfi-9 gnu)       ; set-record-type-printer!
  #:use-module (ice-9 match)
  #:use-module (system base compile)
  #:use-module (system vm frame)
  #:use-module (system vm program)
  #:use-module ((system vm vm) #:select (call-with-stack-overflow-handler))
  #:export (box
            emit now wake-in wake-at bang
            make-grid grid? grid-width grid-height grid-cells
            grid-ref grid-set! grid-build grid-copy rows->grid grid->rows neighbours
            grid-row grid-column
            interpolate resample normalize smooth rotate-data
            buffer->vector vector->buffer
            evolve iterate around
            draw drawing? drawing-width drawing-height
            push pop translate rotate scale reset-matrix
            fill no-fill stroke no-stroke stroke-weight background
            ink grey paper rgb hsv
            point line rect rounded-rect circle ellipse arc
            polyline polygon regular-polygon bezier quad-bezier curve
            begin-shape vertex end-shape
            text text-size text-align draw-grid stamp
            drawing->svg save-svg
            ;; sounds: named as in Pure Data, which also keeps them from hiding Scheme's
            ;; own filter and delay
            sound? osc~ noise~ pluck~ kick~ snare~ hihat~ envelope~ filter~ clip~ limit~
            buffer buffer? buffer-build buffer-rate buffer-length buffer-channels buffer-ref buffer-set load-wav
            harmonic~ wavetable~ sample~ read~
            slope~ samplehold~ follow~ onset~ compressor~ shift~ decimate~
            dust~ particle~ wander~ hold~ resonator~ fold~ lpg~ chorus~
            delay~ reverb~ chaos~ +~ -~ *~ stereo~ pan~ left~ right~ pitch~ gate~ in~
            scale~ smooth~ crossfade~
            clamp lerp remap dist noise pi tau deg mtof ftom
            ;; helpers that `box` expands into; not for direct use
            make-definition make-output set-face-size!
            ;; for listener.scm
            document! subject! subject-of documentation documented-names
            attempt value->plain plain->value start-run! emitted output?
            thing? thing-value
            ;; for C++
            glider-read glider-write glider-load glider-page-parts glider-read-page glider-declaration? glider-in-box? glider-new glider-carry
            glider-buffer-parts glider-make-buffer glider-install-wav-reader!
            glider-run glider-draw glider-save-svg glider-sound-plan))

;;; ---------------------------------------------------------- documentation ---
;;; Everything explains itself: each definition below is preceded by a (document! ...)
;;; saying how to use it, and that is what (describe 'emit) shows in a listener.
;;; Keeping the words beside the code is the best way to stop them going stale. A
;;; test fails if anything is left out.
;;;
;;; Guile has a feature like this built in (a string at the top of a procedure), but
;;; it can't be used for plain variables like `ink`, or for macros like `box`.

(define *documentation* (make-hash-table))   ; name -> (example . explanation)
(define (document! name example explanation)
  (hashq-set! *documentation* name (cons example explanation))
  (hashq-set! *subjects* name *subject*))

;; Every entry belongs to a subject, which is where Help puts it. (subject! "Grids") is a
;; heading: it covers all the entries that follow, until the next one.
(define *subject* "")
(define *subjects* (make-hash-table))        ; name -> subject
(define (subject! subject) (set! *subject* subject))
(define (subject-of name) (hashq-ref *subjects* name))
(define (documentation name) (hashq-ref *documentation* name))
(define (documented-names)
  (sort (hash-map->list (lambda (name _) name) *documentation*)
        (lambda (a b) (string<? (symbol->string a) (symbol->string b)))))

;;; ------------------------------------------------------------------ grids ---
;;; A grid is a width, a height, and all its cells in one long row.
;;;
;;; A cell can hold anything: a number, a symbol, a list... But most grids hold small whole
;;; numbers, and those can be packed tightly. So there are two ways of storing the row:
;;;   - a bytevector, one byte a cell, if every cell is a whole number from 0 to 255
;;;   - an ordinary vector, eight bytes a cell and more, if any of them is something else
;;; Nobody using a grid has to care. It starts out packed, and is unpacked (once) when
;;; somebody puts in something that won't fit.

(define-record-type grid
  (%make-grid width height cells)
  grid?
  (width grid-width)
  (height grid-height)
  (cells grid-cells set-grid-cells!))

;; Would this fit in a byte? Only exact numbers do: 1.0 isn't quite the same thing as 1, so it
;; stays as it is.
(define-inlinable (byte? v) (and (exact-integer? v) (<= 0 v 255)))

;; Read and change a row of cells, however it's stored.
(define-inlinable (cells-ref cells i)
  (if (bytevector? cells) (bytevector-u8-ref cells i) (vector-ref cells i)))

(define (unpack cells)
  (let* ((n (bytevector-length cells)) (out (make-vector n 0)))
    (do ((i 0 (+ i 1))) ((= i n) out)
      (vector-set! out i (bytevector-u8-ref cells i)))))

;; Put a value in, and return the row to use from now on. That's the same one, unless it
;; had to be unpacked.
(define-inlinable (cells-put cells i v)
  (if (and (bytevector? cells) (byte? v))
      (begin (bytevector-u8-set! cells i v) cells)
      (cells-put-anything cells i v)))
(define (cells-put-anything cells i v)
  (let ((cells (if (bytevector? cells) (unpack cells) cells)))
    (vector-set! cells i v)
    cells))

(subject! "Grids")
(document! 'make-grid
  "(make-grid width height [value])"
  "A new grid with every cell set to value, or 0. A cell can hold anything.")
(define* (make-grid width height #:optional (value 0))
  (%make-grid width height
              (if (byte? value) (make-bytevector (* width height) value) (make-vector (* width height) value))))

(document! 'grid? "(grid? value)" "Is this a grid?")
(document! 'grid-width "(grid-width grid)" "How many columns a grid has.")
(document! 'grid-height "(grid-height grid)" "How many rows a grid has.")
(document! 'grid-cells
  "(grid-cells grid)"
  "All the cells in one long row, top row first. The cell at x, y is number y * width + x. It's a bytevector if they're all whole numbers from 0 to 255, or else a vector. See also grid->rows, which always gives lists.")
(document! 'grid-ref
  "(grid-ref grid x y)"
  "The cell at column x, row y. The edges wrap round.")
(document! 'grid-set!
  "(grid-set! grid x y value)"
  "Change the cell at column x, row y to anything you like. The edges wrap round. This alters the grid itself: use grid-copy first to keep the old one.")

;; Print as #<grid 64x64>, not as thousands of numbers.
(set-record-type-printer! grid
  (lambda (g port) (format port "#<grid ~ax~a>" (grid-width g) (grid-height g))))

;; `define-inlinable` pastes the body in wherever it's used, which saves a
;; procedure call per cell. Worth it for something called a million times.
;;
;; `modulo` makes the edges wrap round, so the cell to the left of column 0 is the
;; last column. That's what most automata want.
(define-inlinable (grid-ref g x y)
  (let ((w (grid-width g)))
    (cells-ref (grid-cells g) (+ (* w (modulo y (grid-height g))) (modulo x w)))))

(define-inlinable (grid-set! g x y value)
  (let* ((w (grid-width g))
         (before (grid-cells g))
         (after (cells-put before (+ (* w (modulo y (grid-height g))) (modulo x w)) value)))
    (unless (eq? before after) (set-grid-cells! g after))))

;; Make a new grid by asking (f x y) what goes in each cell.
(document! 'grid-build
  "(grid-build width height f)"
  "A new grid. (f x y) is called for every cell, and says what goes in it.")
(define-inlinable (grid-build width height f)
  (let row ((y 0) (cells (make-bytevector (* width height) 0)))
    (if (>= y height)
        (%make-grid width height cells)
        (let column ((x 0) (cells cells))
          (if (>= x width)
              (row (+ y 1) cells)
              (column (+ x 1) (cells-put cells (+ (* y width) x) (f x y))))))))

(document! 'grid-copy
  "(grid-copy grid)"
  "Another grid just like it, which can be changed without altering the first.")
(define (grid-copy g)
  (let ((cells (grid-cells g)))
    (%make-grid (grid-width g) (grid-height g)
                (if (bytevector? cells) (bytevector-copy cells) (vector-copy cells)))))

(document! 'rows->grid
  "(rows->grid rows)"
  "A grid from a list of rows, the first at the top. Each row is a list or a vector, and all must be the same length. (rows->grid (iterate step row 100)) shows the history of a row.")
(define (rows->grid rows)
  (let* ((rows (map (lambda (row)
                      (cond ((vector? row) row)
                            ((list? row) (list->vector row))
                            (else (error "rows->grid: each row must be a list or a vector, not" row))))
                    rows))
         (width (if (null? rows) 0 (vector-length (car rows)))))
    (unless (every (lambda (row) (= width (vector-length row))) rows)
      (error "rows->grid: the rows must all be the same length, but they are" (map vector-length rows)))
    (let ((all (list->vector rows)))
      (grid-build width (vector-length all) (lambda (x y) (vector-ref (vector-ref all y) x))))))

(document! 'grid-row "(grid-row g y)" "Row y as a list, wrapping like grid-ref.")
(define (grid-row g y)
  (if (zero? (grid-height g)) '() (list-tabulate (grid-width g) (lambda (x) (grid-ref g x y)))))
(document! 'grid-column "(grid-column g x)" "Column x as a list, wrapping like grid-ref.")
(define (grid-column g x)
  (if (zero? (grid-width g)) '() (list-tabulate (grid-height g) (lambda (y) (grid-ref g x y)))))

(document! 'grid->rows
  "(grid->rows grid)"
  "A grid as a list of rows, each a list, the top one first.")
(define (grid->rows g)
  (map (lambda (y) (map (lambda (x) (grid-ref g x y)) (iota (grid-width g)))) (iota (grid-height g))))

(document! 'neighbours
  "(neighbours grid x y)"
  "The sum of the eight cells around column x, row y, which must be inside the grid. The edges wrap round.")
;; The sum of the eight cells around (x, y), wrapping at the edges. Working out
;; the wrapped rows and columns once each is much quicker than eight grid-refs.
(define (neighbours g x y)
  (let* ((w (grid-width g)) (h (grid-height g)) (cells (grid-cells g))
         (left (if (= x 0) (- w 1) (- x 1)))
         (right (if (= x (- w 1)) 0 (+ x 1)))
         (above (* w (if (= y 0) (- h 1) (- y 1))))
         (here (* w y))
         (below (* w (if (= y (- h 1)) 0 (+ y 1)))))
    ;; `ref` is how to read a cell. Finding out how they're stored once, and not eight
    ;; times, keeps this quick.
    (define-syntax-rule (sum ref)
      (+ (ref cells (+ above left)) (ref cells (+ above x)) (ref cells (+ above right))
         (ref cells (+ here left)) (ref cells (+ here right))
         (ref cells (+ below left)) (ref cells (+ below x)) (ref cells (+ below right))))
    (if (bytevector? cells) (sum bytevector-u8-ref) (sum vector-ref))))

;;; --------------------------------------------------------------- automata ---
;;; Every automaton, from Wolfram's rules to Life, has the same three parts:
;;;   a world - cells, each holding something
;;;   a view  - which other cells each one can see, as steps away from itself
;;;   a rule  - what it saw, turned into what it becomes
;;; `evolve` puts them together for one generation. All the cells change at once: each
;;; one sees the OLD world, however many have already been worked out.

(subject! "Automata")
(document! 'around
  "around"
  "A view for `evolve` on a grid: the cell itself, then the eight around it, starting at the top left. It's just a list of (across down) steps, so you can write your own: '((0 0) (0 -1) (-1 0) (1 0) (0 1)) is itself, then above, left, right and below.")
(define around '((0 0) (-1 -1) (0 -1) (1 -1) (-1 0) (1 0) (-1 1) (0 1) (1 1)))

(document! 'evolve
  "(evolve world view rule [#:edge value])"
  "One generation of a cellular automaton: a new world, of the same kind. The world is a list, a vector or a grid, and its cells can hold anything. The view says which cells each one sees, as steps away from itself: '(-1 0 1) is left, itself and right in a list, and a grid needs (across down) steps, such as `around`. The rule is given what's in those cells, in that order, and says what the cell becomes. The edges wrap round, unless #:edge says what is out there. (evolve '(0 0 1 0 0) '(-1 1) (lambda (l r) (if (= l r) 0 1))) is (0 1 0 1 0).")
(define nothing (list 'nothing))   ; a new list is `eq?` to nothing else, so it can't be mistaken for a value
(define* (evolve world view rule #:key (edge nothing))
  ;; 1. Be clear about mistakes, as the errors further down would be baffling.
  (define flat? (not (grid? world)))
  (define (whole? n) (and (integer? n) (exact? n)))
  (unless (or (list? world) (vector? world) (grid? world))
    (error "evolve: the world must be a list, a vector or a grid, not" world))
  (unless (procedure? rule) (error "evolve: the rule must be a procedure, not" rule))
  (unless (list? view) (error "evolve: the view must be a list of steps, such as (-1 0 1), not" view))
  (for-each
    (lambda (step)
      (unless (if flat?
                  (whole? step)
                  (and (list? step) (= 2 (length step)) (every whole? step)))
        (error (if flat?
                   "evolve: in a list or vector, each step in the view must be a whole number, not"
                   "evolve: in a grid, each step in the view must be (across down), such as (-1 0), not")
               step)))
    view)
  ;; 2. A list or a vector is a grid with one row.
  (let* ((cells (cond ((grid? world) (grid-cells world)) ((list? world) (list->vector world)) (else world)))
         (w (if flat? (vector-length cells) (grid-width world)))
         (h (if flat? 1 (grid-height world)))
         (next (evolve-cells cells w h
                             (if flat? (map (lambda (step) (list step 0)) view) view)
                             rule edge)))
    ;; 3. Give back the same kind of thing we were given.
    (cond ((grid? world) (%make-grid w h next))
          ((list? world) (if (bytevector? next) (bytevector->u8-list next) (vector->list next)))
          (else (if (bytevector? next) (unpack next) next)))))

(define (evolve-cells cells w h view rule edge)
  ;; Wrapping round means a division, which is slow, and only cells near an edge need it.
  ;; For the rest, a step is always the same distance along the row of cells: two down
  ;; and one across is 2 * w + 1. So work those distances out once.
  ;;
  ;; The steps are kept backwards, because the easy way to build a list is from its end.
  (define steps (reverse view))
  (define jumps (map (lambda (s) (+ (* w (cadr s)) (car s))) steps))
  (define (furthest pick sign) (fold (lambda (s far) (max far (* sign (pick s)))) 0 view))
  (define left (furthest car -1))
  (define right (- w (furthest car 1)))
  (define top (furthest cadr -1))
  (define bottom (- h (furthest cadr 1)))

  (define (see-inside i)
    (let look ((jumps jumps) (seen '()))
      (if (null? jumps)
          seen
          (look (cdr jumps) (cons (cells-ref cells (+ i (car jumps))) seen)))))
  (define (see-near-edge x y)
    (let look ((steps steps) (seen '()))
      (if (null? steps)
          seen
          (let ((x (+ x (caar steps))) (y (+ y (cadar steps))))
            (look (cdr steps)
                  (cons (if (or (eq? edge nothing) (and (< -1 x w) (< -1 y h)))
                            (cells-ref cells (+ (* w (modulo y h)) (modulo x w)))
                            edge)
                        seen))))))

  (let row ((y 0) (out (make-bytevector (* w h) 0)))
    (if (= y h)
        out
        (let ((safe? (and (<= top y) (< y bottom))))
          (let column ((x 0) (out out))
            (if (= x w)
                (row (+ y 1) out)
                (let ((i (+ (* y w) x)))
                  (column (+ x 1)
                          (cells-put out i
                                     (apply rule (if (and safe? (<= left x) (< x right))
                                                     (see-inside i)
                                                     (see-near-edge x y))))))))))))

(document! 'iterate
  "(iterate step start n)"
  "A list of start, (step start), (step (step start)) and so on, n steps in all, so it's n + 1 long. It isn't only for automata: (iterate (lambda (x) (* 2 x)) 1 8) counts in doubles. Use (last (iterate ...)) for just the end of it.")
(define (iterate step start n)
  (let loop ((n n) (now start) (past '()))
    (if (<= n 0)
        (reverse (cons now past))
        (loop (- n 1) (step now) (cons now past)))))

(subject! "Numbers and angles")
(document! 'clamp
  "(clamp value low high)"
  "value, kept between low and high.")
(define (clamp value low high) (max low (min high value)))
(document! 'lerp
  "(lerp a b t)"
  "Part of the way from a to b: a when t is 0, b when t is 1.")
(define (lerp a b t) (+ a (* t (- b a))))
(document! 'remap
  "(remap value low1 high1 low2 high2)"
  "Move a value from one range to the matching place in another. This is `map` in Processing, but Scheme already uses that name.")
(define (remap value low1 high1 low2 high2)
  (+ low2 (* (- high2 low2) (/ (- value low1) (- high1 low1)))))
(document! 'dist
  "(dist x1 y1 x2 y2)"
  "How far apart two points are.")
(define (dist x1 y1 x2 y2) (sqrt (+ (expt (- x2 x1) 2) (expt (- y2 y1) 2))))
;; NOISE, in the sense of smooth randomness rather than hiss. This is Ken Perlin's method.
;; Imagine graph paper with an arrow at every corner, each pointing in a random direction.
;; To find the height at some point:
;;   1. For each corner of the square it's in, how far along that corner's arrow is it? This
;;      is a "dot product": positive ahead of the arrow, and negative behind it.
;;   2. Blend the answers, counting the nearest corners most.
;; Neighbouring points share corners, so their heights are similar. That's the whole trick.
;; With z there's a cube instead of a square, and eight corners instead of four.

;; The arrows are picked by a fixed shuffle of 0 to 255. It's always the same one, so that a
;; drawing looks the same each time a document is opened. The numbers that do the shuffling
;; come from a "linear congruential generator", the simplest kind there is. Its low digits
;; aren't very random, so we use the higher ones.
(define noise-table
  (let ((v (list->vector (iota 256))))
    (let shuffle ((i 255) (seed 12345))
      (if (= i 0)
          v
          (let* ((seed (modulo (+ (* seed 1103515245) 12345) 2147483648))
                 (j (modulo (quotient seed 65536) (+ i 1)))
                 (swapped (vector-ref v i)))
            (vector-set! v i (vector-ref v j))
            (vector-set! v j swapped)
            (shuffle (- i 1) seed))))))

;; logand keeps the last 8 bits, which wraps any whole number, even a negative one, into the table.
(define (noise-pick n) (vector-ref noise-table (logand n 255)))

;; Step 1. The arrows point to the middles of a cube's twelve edges, such as (1, 1, 0), so a
;; dot product is just an addition. Four are used twice, to make a round 16.
(define (noise-along corner x y z)
  (case (logand corner 15)
    ((0 12) (+ x y)) ((1 14) (- y x)) ((2) (- x y)) ((3) (- (+ x y)))
    ((4) (+ x z)) ((5) (- z x)) ((6) (- x z)) ((7) (- (+ x z)))
    ((8) (+ y z)) ((9 13) (- z y)) ((10) (- y z)) (else (- (+ y z)))))

;; Step 2 blends with an S-shaped curve and not a straight line, or you'd see the graph paper.
(define (noise-ease t) (* t t t (+ 10. (* t (- (* t 6.) 15.)))))

(document! 'noise
  "(noise x y [z])"
  "Smooth randomness, from 0 to 1: nearby points get similar values, and the same point always gets the same one. Move in small steps, such as (noise (* 0.02 x) (* 0.02 y)), as it's exactly 1/2 at every whole number. Change z slowly to make the pattern drift.")
(define* (noise x y #:optional (z 0))
  (let* ((fx (floor x)) (fy (floor y)) (fz (floor z))
         (i (inexact->exact fx)) (j (inexact->exact fy)) (k (inexact->exact fz))
         ;; where we are inside the cube, from 0 to 1 each way. (Adding 0. avoids exact
         ;; fractions, which are slow.)
         (x (+ 0. (- x fx))) (y (+ 0. (- y fy))) (z (+ 0. (- z fz)))
         (across (noise-ease x)) (down (noise-ease y)))
    (define (corner di dj dk)
      (noise-along (noise-pick (+ i di (noise-pick (+ j dj (noise-pick (+ k dk))))))
                   (- x di) (- y dj) (- z dk)))
    (define (layer dk)   ; one face of the cube
      (lerp (lerp (corner 0 0 dk) (corner 1 0 dk) across)
            (lerp (corner 0 1 dk) (corner 1 1 dk) across)
            down))
    ;; Without a z we're right on the first face, and the other wouldn't count for anything.
    (let ((height (if (= z 0) (layer 0) (lerp (layer 0) (layer 1) (noise-ease z)))))
      (clamp (+ 0.5 (* 0.5 height)) 0. 1.))))

(document! 'mtof
  "(mtof note)"
  "The pitch in Hz of a MIDI note number: 60 is middle C, and 69 is 440 Hz.")
(define (mtof note) (* 440 (expt 2. (/ (- note 69) 12))))
(document! 'ftom
  "(ftom hz)"
  "The MIDI note number of a pitch in Hz, with a fraction if it falls between two.")
(define (ftom hz) (+ 69 (* 12 (/ (log (/ hz 440.)) (log 2)))))
(document! 'pi "pi" "Half a turn, in radians.")
(define pi 3.141592653589793)
(document! 'tau "tau" "A whole turn, in radians.")
(define tau (* 2 pi))
(document! 'deg
  "(deg degrees)"
  "Degrees turned into radians, which is what angles are measured in here, as they are for sin and cos: (rotate (deg 45)).")
(define (deg degrees) (* degrees (/ pi 180)))

;; A finished drawing. See "drawing", further down.
(define-record-type drawing
  (make-drawing width height shapes count)
  drawing?
  (width drawing-width)
  (height drawing-height)
  (shapes drawing-shapes)      ; oldest first. See record!
  (count drawing-count))
(set-record-type-printer! drawing
  (lambda (d port)
    (format port "#<drawing ~ax~a, ~a shape~a>" (drawing-width d) (drawing-height d)
            (drawing-count d) (if (= 1 (drawing-count d)) "" "s"))))

;;; ----------------------------------------------- what a running box can do ---

(subject! "Sequences")

;; Index a list once, even when we need many samples from it.
(define (indexed xs) (if (vector? xs) xs (list->vector xs)))
(define (build-like xs n f)
  (let ((v (make-vector n)))
    (do ((i 0 (+ 1 i))) ((= i n) (if (vector? xs) v (vector->list v)))
      (vector-set! v i (f i)))))

(document! 'interpolate "(interpolate xs index)"
  "Read a list or vector at a fractional index. Between samples use a straight line, beyond either end use the nearest value.")
(define (interpolate xs index)
  (let* ((v (indexed xs)) (last (- (vector-length v) 1)))
    (when (< last 0) (error "cannot interpolate an empty sequence"))
    (let* ((x (clamp index 0 last)) (i (inexact->exact (floor x))))
      (if (= x i) (vector-ref v i)
          (lerp (vector-ref v i) (vector-ref v (+ i 1)) (- x i))))))

(document! 'resample "(resample xs count)"
  "Return count evenly spaced samples, including the endpoints. One sample gives the first value. Keeps the list or vector form.")
(define (resample xs count)
  (unless (and (exact-integer? count) (<= 0 count 16777216)) (error "invalid sample count" count))
  (let* ((v (indexed xs)) (step (/ (- (vector-length v) 1) (max 1 (- count 1)))))
    (build-like xs count (lambda (i) (interpolate v (* step i))))))

(document! 'normalize "(normalize xs [peak])"
  "Scale a list or vector so its largest absolute value reaches peak (default 1). Silence stays silent.")
(define* (normalize xs #:optional (peak 1))
  (unless (and (real? peak) (finite? peak) (>= peak 0)) (error "invalid peak" peak))
  (let* ((v (indexed xs)) (n (vector-length v))
         (largest (do ((i 0 (+ i 1)) (m 0 (max m (abs (vector-ref v i))))) ((= i n) m))))
    (build-like xs n (lambda (i) (if (zero? largest) 0 (* peak (/ (vector-ref v i) largest)))))))

(document! 'smooth "(smooth xs [radius])"
  "Average each sample with up to radius neighbours on either side (default 1). The window shrinks at the ends.")
(define* (smooth xs #:optional (radius 1))
  (unless (and (exact-integer? radius) (>= radius 0)) (error "invalid radius" radius))
  (let* ((v (indexed xs)) (n (vector-length v)) (sums (make-vector (+ n 1) 0)))
    (do ((i 0 (+ i 1))) ((= i n))
      (vector-set! sums (+ i 1) (+ (vector-ref sums i) (vector-ref v i))))
    (build-like xs n (lambda (i)
      (let ((a (max 0 (- i radius))) (b (min n (+ i radius 1))))
        (/ (- (vector-ref sums b) (vector-ref sums a)) (- b a)))))))

(document! 'rotate-data "(rotate-data xs places)"
  "Shift a list or vector left with wraparound. Negative places shift right. For turning drawings use rotate.")
(define (rotate-data xs places)
  (unless (exact-integer? places) (error "expected a whole number of places" places))
  (let* ((v (indexed xs)) (n (vector-length v)))
    (build-like xs n (lambda (i) (vector-ref v (modulo (+ i places) n))))))

(subject! "Making a box")
(document! 'bang
  "bang"
  "A value that means nothing except \"go now\".")
(define bang 'bang)

(define *now* 0)
(define *emits* '())       ; newest first
(define *wake* #f)

;; The time this is meant to be happening, in seconds.
(document! 'now
  "(now)"
  "The exact time, in seconds, that this is meant to be happening.")
(define (now) *now*)
(document! 'wake-at
  "(wake-at time)"
  "Inside a box: run its on-wake at this time, in seconds. See `now`.")
(define (wake-at time) (set! *wake* (exact->inexact time)))
(document! 'wake-in
  "(wake-in seconds)"
  "Inside a box: run its on-wake this many seconds from now.")
(define (wake-in seconds) (wake-at (+ *now* seconds)))

;; What an output's name stands for inside a box.
(define-record-type output
  (make-output index name type)
  output?
  (index output-index)
  (name output-name)
  (type output-type))

;; Send a value. (emit out) on its own sends a bang.
(document! 'emit
  "(emit output [value])"
  "Send a value out of a box. Without a value, sends a bang.")
(define* (emit out #:optional (value bang))
  (unless (output? out)
    (error "emit: the first thing must be an output of this box, not" out))
  (let ((type (output-type out)))
    (when (eq? type 'signal) (set! value (sound-to-send value (output-name out))))
    (unless (or (memq type '(any bang signal)) (eq? type (type-of-value value)))
      (error (format #f "output \"~a\" sends a ~a, but was given" (output-name out) type) value))
    (set! *emits* (cons (cons (output-index out)
                              (if (eq? type 'bang) bang (value->plain value)))
                        *emits*))))

(define (type-of-value v)
  (cond ((real? v) 'number)
        ((string? v) 'text)
        ((grid? v) 'grid)
        ((drawing? v) 'drawing)
        ((or (list? v) (vector? v)) 'list)
        ((eq? v bang) 'bang)
        (else 'any)))     ; a procedure, a symbol, #t...

;; C++ only understands a few plain shapes, so translate on the way in and out.
;; A grid travels as #(width height cells), and a drawing as #(width height shapes
;; itself). C++ hands back that last part when the drawing returns to Scheme.
;;
;; Anything else, such as a procedure, is wrapped up as a `thing`. C++ can't look
;; inside one, but it can carry it down a wire and hand it back to Scheme unharmed.
(define-record-type thing (make-thing value) thing? (value thing-value))

(define (value->plain v)
  (cond ((real? v) (exact->inexact v))
        ((or (string? v) (eq? v bang)) v)
        ((grid? v) (vector (grid-width v) (grid-height v) (grid-cells v)))
        ((drawing? v) (vector (drawing-width v) (drawing-height v) (drawing-shapes v) v))
        ((list? v) (map value->plain v))
        ((vector? v) (map value->plain (vector->list v)))
        (else (make-thing v))))

(define (plain->value p)
  (cond ((and (vector? p) (= (vector-length p) 4)) (vector-ref p 3))
        ((vector? p) (%make-grid (vector-ref p 0) (vector-ref p 1) (vector-ref p 2)))
        ((thing? p) (thing-value p))
        ((pair? p) (map plain->value p))
        ;; Whole numbers become exact ones, so they can be used to count and to
        ;; index. Scheme insists on that: (vector-ref v 2.0) is an error.
        ((and (real? p) (inexact? p) (integer? p) (< (abs p) 9e15)) (inexact->exact p))
        (else p)))

;;; ---------------------------------------------------------------- drawing ---
;;; In the style of Processing, and of phosphor and luaplot: set a colour, move the
;;; paper about with translate, rotate and scale, and draw shapes.
;;;
;;; Nothing here is painted straight away. Each command adds a shape to a recording,
;;; and the finished recording is a value: a `drawing`. It can be a notebook's answer,
;;; go down a wire, be stamped into another drawing, or be the face of a box. C++
;;; paints it (src/drawing.cpp), at whatever size is wanted, so it's always sharp.
;;;
;;; TRANSFORMS. A `matrix` is six numbers, #f64(a b c d e f), that say where a point
;;; really goes:   x' = a*x + c*y + e    y' = b*x + d*y + f
;;; Moving, turning and stretching can all be written that way. Better still, doing one
;;; and then another can be boiled down to a single matrix (that's `compose`), so
;;; however many are piled up, each shape needs only one.

;; (The `drawing` record itself is further up, as type-of-value needs it.)
(subject! "Drawing")
(document! 'drawing? "(drawing? value)" "Is it a drawing?")
(document! 'drawing-width "(drawing-width drawing)" "How wide a drawing is.")
(document! 'drawing-height "(drawing-height drawing)" "How tall a drawing is.")

;; Everything about a drawing in progress. There's only one at a time, in *pen*, and #f
;; when nobody is drawing.
(define-record-type pen
  (make-pen width height shapes count matrix fill stroke weight text-size align saved outline)
  pen?
  (width pen-width set-pen-width!)
  (height pen-height set-pen-height!)
  (shapes pen-shapes set-pen-shapes!)     ; newest first
  (count pen-count set-pen-count!)
  (matrix pen-matrix set-pen-matrix!)
  (fill pen-fill set-pen-fill!)           ; a colour, or 0 for none
  (stroke pen-stroke set-pen-stroke!)     ; the same
  (weight pen-weight set-pen-weight!)
  (text-size pen-text-size set-pen-text-size!)   ; 0 means "the usual"
  (align pen-align set-pen-align!)        ; 0 left, 0.5 centre, 1 right
  (saved pen-saved set-pen-saved!)        ; what each `push` put aside
  (outline pen-outline set-pen-outline!)) ; the points since begin-shape, or #f

(define *pen* #f)
(define identity-matrix (f64vector 1 0 0 1 0 0))
(define (fresh-pen width height)
  (make-pen width height '() 0 identity-matrix 0 ink 1 0 0 '() #f))

;; The pen, for the command called `who`. Without one, a shape would vanish without
;; trace, which is baffling, so say what to do about it.
(define (the-pen who)
  (or *pen*
      (error (format #f "~a needs something to draw on. Try (draw (lambda (w h) (~a ...))), or use it in a box's face" who who))))

(define (check-size n)
  (unless (and (real? n) (<= 1 n 4000)) (error "draw: a width or height should be from 1 to 4000, not" n))
  n)

(document! 'draw
  "(draw [width height] (lambda (w h) ...))"
  "Make a drawing. The procedure is given the width and height, 200 by 200 unless you say otherwise, and calls commands such as line and circle. 0, 0 is the top left, and y goes down. It starts with black outlines and no fill.")
(define draw
  (case-lambda
    ((commands) (draw 200 200 commands))
    ((width height commands)
     (unless (procedure? commands)
       (error "draw: wrap the commands in a lambda, like this: (draw (lambda (w h) (circle 100 100 50)))"))
     (let ((mine (fresh-pen (check-size width) (check-size height))) (before *pen*))
       ;; dynamic-wind runs its first and last parts whenever the middle is entered or
       ;; left, even if it's left by an error. So one drawing can be made while in the
       ;; middle of another, and the outer one always gets its pen back.
       (dynamic-wind
         (lambda () (set! *pen* mine))
         (lambda () (commands width height))
         (lambda () (set! *pen* before)))
       (finish mine)))
    (_ (error "draw: should look like (draw (lambda (w h) ...)) or (draw width height (lambda (w h) ...))"))))

(define (finish p)
  (when (pen-outline p) (error "begin-shape: there was no end-shape after it"))
  (make-drawing (pen-width p) (pen-height p) (reverse (pen-shapes p)) (pen-count p)))

(define (set-face-size! width height)
  (set-pen-width! *pen* width)
  (set-pen-height! *pen* height))

;; Add a shape to the recording. It's #(kind matrix numbers fill stroke weight extra),
;; where the kinds are listed in src/drawing.hpp.
(define shape-limit 200000)
(define (add-shape! p shape)
  (when (>= (pen-count p) shape-limit) (error "that's more than 200000 shapes in one drawing"))
  (set-pen-count! p (+ 1 (pen-count p)))
  (set-pen-shapes! p (cons shape (pen-shapes p))))
(define* (record! p kind numbers #:optional (extra ""))
  (add-shape! p (vector kind (pen-matrix p) (list->f64vector numbers)
                        (pen-fill p) (pen-stroke p) (pen-weight p) extra)))

;; Anywhere that wants x and y, a point will do instead: (10 20), (10 . 20) or #(10 20).
;; So (line p q) works as well as (line 0 0 10 10). This flattens them into numbers, and
;; checks there are between `least` and `most`.
(define (numbers who args least most)
  (define (complain)
    (error (format #f "~a needs ~a numbers. ~a, not" who
                   (if (= least most) least (format #f "~a to ~a" least most))
                   (car (documentation who)))
           args))
  (let ((flat (if (every real? args) args
                  (append-map (lambda (a)
                                (cond ((real? a) (list a))
                                      ((list? a) a)
                                      ((pair? a) (list (car a) (cdr a)))
                                      ((vector? a) (vector->list a))
                                      (else (complain))))
                              args))))
    (unless (and (<= least (length flat) most) (every real? flat)) (complain))
    flat))
;; The same for a whole list of points.
(define (points who list-of-points)
  (unless (list? list-of-points) (error (format #f "~a needs a list of points, not" who) list-of-points))
  (append-map (lambda (p) (numbers who (list p) 2 2)) list-of-points))

;;; Colours. The first three aren't fixed colours but parts to play, as black and white
;;; change places in dark mode. The others are a single number: 2^32 + 0xRRGGBBAA.

(subject! "Colours and lines")
(document! 'ink
  "ink"
  "A colour for drawing: black, or white in dark mode.")
(document! 'grey
  "grey"
  "A colour for drawing, quieter than ink.")
(document! 'paper
  "paper"
  "A colour for drawing: that of the background.")
(define ink 1)
(define grey 2)
(define paper 3)

(document! 'rgb
  "(rgb red green blue [alpha])"
  "A colour. Each part goes from 0 to 1. alpha is how solid it is: 1 unless you say otherwise.")
(define* (rgb red green blue #:optional (alpha 1))
  (define (byte part) (inexact->exact (round (* 255 (clamp part 0 1)))))
  (+ 4294967296 (* 16777216 (byte red)) (* 65536 (byte green)) (* 256 (byte blue)) (byte alpha)))

(document! 'hsv
  "(hsv hue saturation value [alpha])"
  "A colour by its hue, how strong it is, and how bright. Each goes from 0 to 1, and the hue goes round and round, so it can just keep increasing.")
(define* (hsv hue saturation value #:optional (alpha 1))
  ;; Going round the wheel, red, green and blue each rise and fall in turn. Each is the
  ;; same up-and-down shape, just started at a different place.
  (define (part offset)
    (let* ((k (+ offset (* 6 hue))) (k (- k (* 6 (floor (/ k 6))))))
      (- value (* value saturation (clamp (min k (- 4 k)) 0 1)))))
  (rgb (part 5) (part 3) (part 1) alpha))

(define (colour who args)
  (match args
    (((and (? integer?) (? exact?) c)) (=> next) (if (or (<= 1 c 3) (>= c 4294967296)) c (next)))
    (((? real? r) (? real? g) (? real? b)) (rgb r g b))
    (((? real? r) (? real? g) (? real? b) (? real? a)) (rgb r g b a))
    (_ (error (format #f "~a needs a colour: ink, grey, paper, (rgb r g b) or (hsv h s v), not" who) args))))

(document! 'fill
  "(fill colour)"
  "Fill in the shapes that follow. The colour is ink, grey, paper, (rgb r g b) or (hsv h s v). (fill r g b) works too.")
(document! 'no-fill
  "(no-fill)"
  "Leave the shapes that follow empty.")
(document! 'stroke
  "(stroke colour)"
  "Outline the shapes that follow in this colour. See `fill`.")
(document! 'no-stroke
  "(no-stroke)"
  "Draw the shapes that follow without an outline.")
(document! 'stroke-weight
  "(stroke-weight width)"
  "How thick lines are. They get thicker as you scale up.")
(document! 'background
  "(background colour)"
  "Cover the whole drawing with a colour.")
(define (fill . args) (set-pen-fill! (the-pen 'fill) (colour 'fill args)))
(define (no-fill) (set-pen-fill! (the-pen 'no-fill) 0))
(define (stroke . args) (set-pen-stroke! (the-pen 'stroke) (colour 'stroke args)))
(define (no-stroke) (set-pen-stroke! (the-pen 'no-stroke) 0))
(define (stroke-weight width) (set-pen-weight! (the-pen 'stroke-weight) (car (numbers 'stroke-weight (list width) 1 1))))
(define (background . args)
  (let ((p (the-pen 'background)))
    (add-shape! p (vector 2 identity-matrix (f64vector 0 0 (pen-width p) (pen-height p))
                          (colour 'background args) 0 1 ""))))

;;; Moving the paper.

;; The matrix that does `second` and then `first`. (That way round because each command
;; works within the ones before it: translate then rotate means "go there, then turn on
;; the spot".)
(define (compose first second)
  (define-syntax-rule (one i) (f64vector-ref first i))
  (define-syntax-rule (two i) (f64vector-ref second i))
  (f64vector (+ (* (one 0) (two 0)) (* (one 2) (two 1)))
             (+ (* (one 1) (two 0)) (* (one 3) (two 1)))
             (+ (* (one 0) (two 2)) (* (one 2) (two 3)))
             (+ (* (one 1) (two 2)) (* (one 3) (two 3)))
             (+ (* (one 0) (two 4)) (* (one 2) (two 5)) (one 4))
             (+ (* (one 1) (two 4)) (* (one 3) (two 5)) (one 5))))
(define (transform! p a b c d e f)
  (set-pen-matrix! p (compose (pen-matrix p) (f64vector a b c d e f))))

(subject! "Moving and turning")
(document! 'push
  "(push)"
  "Remember the position, rotation, scale, colours and line thickness, until the matching (pop).")
(document! 'pop
  "(pop)"
  "Go back to how things were at the last (push).")
(document! 'translate
  "(translate x y)"
  "Move 0, 0 to this point, for what follows.")
(document! 'rotate
  "(rotate angle)"
  "Turn everything that follows around 0, 0, clockwise. The angle is in radians: use (deg 45) for degrees.")
(document! 'scale
  "(scale by) or (scale x y)"
  "Make everything that follows bigger or smaller. A negative number flips it over.")
(document! 'reset-matrix
  "(reset-matrix)"
  "Forget any translate, rotate and scale.")
(define (push)
  (let ((p (the-pen 'push)))
    (set-pen-saved! p (cons (list (pen-matrix p) (pen-fill p) (pen-stroke p) (pen-weight p)
                                  (pen-text-size p) (pen-align p))
                            (pen-saved p)))))
(define (pop)
  (let ((p (the-pen 'pop)))
    (when (null? (pen-saved p)) (error "pop: there was no push to go back to"))
    (for-each (lambda (put! old) (put! p old))
              (list set-pen-matrix! set-pen-fill! set-pen-stroke! set-pen-weight! set-pen-text-size! set-pen-align!)
              (car (pen-saved p)))
    (set-pen-saved! p (cdr (pen-saved p)))))
(define (translate . args)
  (let ((p (the-pen 'translate)) (by (numbers 'translate args 2 2)))
    (transform! p 1 0 0 1 (car by) (cadr by))))
(define (rotate angle)
  (let ((p (the-pen 'rotate)) (a (car (numbers 'rotate (list angle) 1 1))))
    (transform! p (cos a) (sin a) (- (sin a)) (cos a) 0 0)))
(define (scale . args)
  (let* ((p (the-pen 'scale)) (by (numbers 'scale args 1 2)))
    (transform! p (car by) 0 0 (last by) 0 0)))
(define (reset-matrix) (set-pen-matrix! (the-pen 'reset-matrix) identity-matrix))

;;; Shapes.

(subject! "Shapes")
(document! 'point
  "(point x y)"
  "Draw a dot as wide as the stroke-weight.")
(document! 'line
  "(line x1 y1 x2 y2)"
  "Draw a line. x goes right and y goes down. Like every other shape, it takes points as well: (line '(0 0) '(9 9)).")
(document! 'rect
  "(rect x y width height)"
  "Draw a rectangle from its top left corner.")
(document! 'rounded-rect
  "(rounded-rect x y width height radius)"
  "Draw a rectangle with rounded corners.")
(document! 'circle
  "(circle x y radius)"
  "Draw a circle around the point x, y.")
(document! 'ellipse
  "(ellipse x y radius-x radius-y)"
  "Draw an ellipse around the point x, y.")
(document! 'arc
  "(arc x y radius start end)"
  "Draw part of a circle. The angles are in radians, clockwise from three o'clock.")
(document! 'polyline
  "(polyline points)"
  "Draw a line through a list of points, such as ((0 0) (10 5) (20 0)).")
(document! 'polygon
  "(polygon points)"
  "Draw a closed shape with these corners.")
(document! 'regular-polygon
  "(regular-polygon x y radius sides [rotation])"
  "Draw a triangle, square, pentagon and so on, around the point x, y. The first corner is at the top.")
(document! 'bezier
  "(bezier x1 y1 cx1 cy1 cx2 cy2 x2 y2)"
  "Draw a curve from x1, y1 to x2, y2, pulled towards two control points on the way.")
(document! 'quad-bezier
  "(quad-bezier x1 y1 cx cy x2 y2)"
  "Draw a curve pulled towards one control point.")
(document! 'curve
  "(curve points [closed? [tension]])"
  "Draw a smooth curve THROUGH a list of points. A tension of 0 gives straight lines, 0.5 is usual, and more bulges.")
(define (point . args) (record! (the-pen 'point) 7 (numbers 'point args 2 2)))
(define (line . args) (record! (the-pen 'line) 0 (numbers 'line args 4 4)))
(define (rect . args) (record! (the-pen 'rect) 2 (numbers 'rect args 4 4)))
(define (rounded-rect . args) (record! (the-pen 'rounded-rect) 3 (numbers 'rounded-rect args 5 5)))
(define (circle . args)
  (let ((n (numbers 'circle args 3 3)))
    (record! (the-pen 'circle) 4 (list (car n) (cadr n) (caddr n) (caddr n)))))
(define (ellipse . args) (record! (the-pen 'ellipse) 4 (numbers 'ellipse args 4 4)))
(define (arc . args) (record! (the-pen 'arc) 5 (numbers 'arc args 5 5)))
(define (polyline list-of-points) (record! (the-pen 'polyline) 0 (points 'polyline list-of-points)))
(define (polygon list-of-points) (record! (the-pen 'polygon) 1 (points 'polygon list-of-points)))
(define (regular-polygon . args)
  (match (numbers 'regular-polygon args 4 5)
    ((x y radius sides . rest)
     (unless (and (integer? sides) (<= 3 sides 1000)) (error "regular-polygon: the number of sides should be a whole number, 3 or more, not" sides))
     (record! (the-pen 'regular-polygon) 1
              (append-map (lambda (i)
                            (let ((a (+ (if (null? rest) 0 (car rest)) (/ pi -2) (* tau (/ i sides)))))
                              (list (+ x (* radius (cos a))) (+ y (* radius (sin a))))))
                          (iota (inexact->exact sides)))))))
(define (bezier . args) (record! (the-pen 'bezier) 6 (numbers 'bezier args 8 8)))
(define (quad-bezier . args)
  (match (numbers 'quad-bezier args 6 6)
    ;; The same curve can always be made with two control points, each two thirds of the
    ;; way towards the single one.
    ((x1 y1 cx cy x2 y2)
     (record! (the-pen 'quad-bezier) 6
              (list x1 y1 (lerp x1 cx 2/3) (lerp y1 cy 2/3) (lerp x2 cx 2/3) (lerp y2 cy 2/3) x2 y2)))))

;; A "Catmull-Rom spline": between each pair of points goes a bezier. At every point the
;; curve heads the way the points either side of it lie, so neighbouring pieces agree
;; about the direction and the join can't be seen.
(define* (curve list-of-points #:optional (closed? #f) (tension 0.5))
  (let* ((p (the-pen 'curve))
         (all (list->vector (map (lambda (one) (numbers 'curve (list one) 2 2))
                                 (if (list? list-of-points) list-of-points (points 'curve list-of-points)))))
         (count (vector-length all)))
    (define (at i)
      (vector-ref all (if closed? (modulo i count) (clamp i 0 (- count 1)))))
    ;; The control point next to point i, on the side given by `way` (1 or -1).
    (define (control i way)
      (map (lambda (here before after) (+ here (* way tension 1/3 (- after before))))
           (at i) (at (- i 1)) (at (+ i 1))))
    (when (>= count 2)
      (record! p (if closed? 8 6)
               (append (at 0)
                       (append-map (lambda (i) (append (control i 1) (control (+ i 1) -1) (at (+ i 1))))
                                   (iota (if closed? count (- count 1)))))))))

(document! 'begin-shape
  "(begin-shape)"
  "Start a shape made of points. Call (vertex x y) for each one, then (end-shape). Handy in a loop.")
(document! 'vertex
  "(vertex x y)"
  "Add a point to the shape started by (begin-shape).")
(document! 'end-shape
  "(end-shape [closed?])"
  "Draw the shape made since (begin-shape). (end-shape #t) joins its end to its start.")
(define (begin-shape) (set-pen-outline! (the-pen 'begin-shape) '()))
(define (vertex . args)
  (let ((p (the-pen 'vertex)))
    (unless (pen-outline p) (error "vertex: call (begin-shape) first"))
    (set-pen-outline! p (append-reverse (numbers 'vertex args 2 2) (pen-outline p)))))
(define* (end-shape #:optional (closed? #f))
  (let ((p (the-pen 'end-shape)))
    (unless (pen-outline p) (error "end-shape: call (begin-shape) first"))
    (record! p (if closed? 1 0) (reverse (pen-outline p)))
    (set-pen-outline! p #f)))

(subject! "Shapes")
(document! 'text
  "(text string x y [size])"
  "Write some text with its top left corner at x, y. It's in the fill colour, or ink if there's none.")
(document! 'text-size
  "(text-size size)"
  "How tall the text that follows is.")
(document! 'text-align
  "(text-align 'centre)"
  "Which part of the text goes at the x you give: 'left, 'centre or 'right.")
(define (text string . args)
  (let* ((p (the-pen 'text)) (n (numbers 'text args 2 3)))
    (record! p 9 (list (car n) (cadr n) (if (= 3 (length n)) (caddr n) (pen-text-size p)) (pen-align p))
             (if (string? string) string (object->string string display)))))
(define (text-size size) (set-pen-text-size! (the-pen 'text-size) (car (numbers 'text-size (list size) 1 1))))
(define (text-align where)
  (set-pen-align! (the-pen 'text-align)
                  (case where ((left) 0) ((centre center) 0.5) ((right) 1)
                    (else (error "text-align: should be 'left, 'centre or 'right, not" where)))))

(subject! "Shapes")
(document! 'draw-grid
  "(draw-grid grid x y width height)"
  "Draw a grid, stretched to this size. Cells that are 0 or #f are left clear, and fractions between 0 and 1 are faint. Anything else is filled in.")
(define (draw-grid g . args)
  (unless (grid? g) (error "draw-grid: the first thing must be a grid, not" g))
  ;; A copy, in case the grid is altered later on.
  (record! (the-pen 'draw-grid) 10 (numbers 'draw-grid args 4 4)
           (let ((g (grid-copy g))) (vector (grid-width g) (grid-height g) (grid-cells g)))))

(document! 'stamp
  "(stamp drawing [x y])"
  "Put a whole drawing inside this one, with its top left corner at x, y. It follows translate, rotate and scale, but keeps its own colours.")
(define (stamp d . args)
  (unless (drawing? d) (error "stamp: the first thing must be a drawing, not" d))
  (let* ((p (the-pen 'stamp))
         (at (if (null? args) '(0 0) (numbers 'stamp args 2 2)))
         (matrix (compose (pen-matrix p) (f64vector 1 0 0 1 (car at) (cadr at)))))
    ;; Its shapes were recorded with matrices of their own, which now work within ours.
    ;; Neighbouring shapes usually share one, so don't work it out again each time.
    (let loop ((shapes (drawing-shapes d)) (old #f) (new #f))
      (unless (null? shapes)
        (let* ((s (car shapes)) (its (vector-ref s 1))
               (new (if (eq? its old) new (compose matrix its)))
               (copy (vector-copy s)))
          (vector-set! copy 1 new)
          (add-shape! p copy)
          (loop (cdr shapes) its new))))))

;;; ------------------------------------------------------------- saving as SVG ---
;;; SVG is a picture written as text: <path d="M 0 0 L 9 9"/> is a line. Its curves are
;;; the same beziers as ours, so they're saved as true curves, which stay smooth at any
;;; size and can be edited in a program such as Inkscape.
;;;
;;; SVG has transforms as well, but we work out where everything ends up and write that.
;;; It makes simpler files, which more programs (and plotters) understand.

;; Three decimal places are plenty, and keep files small. No "-0.0" or "1e-17".
(define (svg-number n)
  (let* ((thousandths (inexact->exact (round (* 1000 n)))) (whole (quotient thousandths 1000)))
    (if (= thousandths (* 1000 whole))
        (number->string whole)
        (number->string (exact->inexact (/ thousandths 1000))))))

;; A colour as (text . how solid). On paper, ink is always dark.
(define (svg-colour c)
  (case c
    ((1) '("#111111" . 1)) ((2) '("#9a9a9a" . 1)) ((3) '("#ffffff" . 1))
    (else (cons (string-append "#" (string-pad (number->string (quotient (- c 4294967296) 256) 16) 6 #\0))
                (/ (modulo c 256) 255)))))
;; For example: fill="#ff0000" fill-opacity="0.5"
(define (svg-paint name c)
  (if (eqv? c 0)
      (format #f " ~a=\"none\"" name)
      (let ((it (svg-colour c)))
        (string-append (format #f " ~a=\"~a\"" name (car it))
                       (if (= 1 (cdr it)) "" (format #f " ~a-opacity=\"~a\"" name (svg-number (cdr it))))))))

;; Some characters mean something in SVG, so they have to be spelled out. Control
;; characters aren't allowed at all.
(define (svg-escape words)
  (string-concatenate
    (map (lambda (c)
           (case c
             ((#\<) "&lt;") ((#\>) "&gt;") ((#\&) "&amp;") ((#\") "&quot;")
             (else (if (or (char<? c #\space) (memv (char->integer c) '(#xFFFE #xFFFF))) " " (string c)))))
         (string->list words))))

;; One shape, as text, or "" if there's nothing to see.
(define (shape->svg s)
  (match s
    (#(kind matrix packed fill stroke weight extra)
     (define n (f64vector->list packed))
     (define-syntax-rule (m i) (f64vector-ref matrix i))
     ;; How much bigger the matrix makes a length, on average.
     (define size (sqrt (abs (- (* (m 0) (m 3)) (* (m 1) (m 2))))))
     (define thickness (max 0.5 (* weight size)))
     ;; Where a point ends up, as "x y".
     (define (at x y)
       (string-append (svg-number (+ (* (m 0) x) (* (m 2) y) (m 4))) " "
                      (svg-number (+ (* (m 1) x) (* (m 3) y) (m 5)))))
     (define (path commands filled outlined)
       (format #f "<path d=\"~a\"~a~a/>\n" (string-join commands " ")
               (svg-paint "fill" filled)
               (if (eqv? outlined 0) ""
                   (string-append (svg-paint "stroke" outlined) " stroke-width=\"" (svg-number thickness) "\""))))
     (define (shape . commands) (path commands fill stroke))
     ;; "L x y L x y ..." for the rest of a list of numbers, or with C, three points each.
     (define (lines rest)
       (match rest ((x y . more) (cons (string-append "L " (at x y)) (lines more))) (_ '())))
     (define (curves rest)
       (match rest
         ((a b c d e f . more) (cons (string-append "C " (at a b) " " (at c d) " " (at e f)) (curves more)))
         (_ '())))
     (define (move x y) (string-append "M " (at x y)))
     ;; Part of an ellipse as beziers, a quarter turn or less in each. A bezier can't be
     ;; exactly round, but this well-known recipe is within 0.03%.
     (define (round-part x y rx ry start end)
       (let* ((count (max 1 (inexact->exact (ceiling (- (/ (abs (- end start)) (/ pi 2)) 1e-9)))))
              (step (/ (- end start) count))
              (pull (* 4/3 (tan (/ step 4)))))
         (curves
           (append-map
             (lambda (i)
               (let* ((a (+ start (* i step))) (b (+ a step)))
                 (list (+ x (* rx (- (cos a) (* pull (sin a))))) (+ y (* ry (+ (sin a) (* pull (cos a)))))
                       (+ x (* rx (+ (cos b) (* pull (sin b))))) (+ y (* ry (- (sin b) (* pull (cos b)))))
                       (+ x (* rx (cos b))) (+ y (* ry (sin b))))))
             (iota count)))))
     (define (whole-ellipse x y rx ry) `(,(move (+ x rx) y) ,@(round-part x y rx ry 0 tau) "Z"))
     (define (box x y w h) (list (move x y) (string-append "L " (at (+ x w) y)) (string-append "L " (at (+ x w) (+ y h)))
                                 (string-append "L " (at x (+ y h))) "Z"))
     (define (fine? x) (and (finite? x) (< (abs x) 1e7)))
     (cond
       ;; The same things that src/drawing.cpp refuses to draw.
       ((not (and (every fine? n) (every fine? (f64vector->list matrix)) (finite? weight) (> size 0))) "")
       (else
        (match (cons kind n)
          ((0 x y x2 y2 . rest) (apply shape (move x y) (lines (cons* x2 y2 rest))))
          ((1 x y x2 y2 . rest) (apply shape (append (list (move x y)) (lines (cons* x2 y2 rest)) '("Z"))))
          ((2 x y w h) (apply shape (box x y w h)))
          ((3 x y w h radius)
           (let* ((x (min x (+ x w))) (y (min y (+ y h))) (w (abs w)) (h (abs h))
                  (r (clamp radius 0 (/ (min w h) 2))) (q (/ pi 2))
                  (left (+ x r)) (right (- (+ x w) r)) (top (+ y r)) (bottom (- (+ y h) r)))
             (apply shape
               `(,(move (+ x w) bottom) ,@(round-part right bottom r r 0 q)
                 ,@(lines (list left (+ y h))) ,@(round-part left bottom r r q (* 2 q))
                 ,@(lines (list x top)) ,@(round-part left top r r (* 2 q) (* 3 q))
                 ,@(lines (list right y)) ,@(round-part right top r r (* 3 q) (* 4 q)) "Z"))))
          ((4 x y rx ry) (apply shape (whole-ellipse x y rx ry)))
          ((5 x y r start end)
           (apply shape (move (+ x (* r (cos start))) (+ y (* r (sin start)))) (round-part x y r r start end)))
          ((6 x y . rest) (apply shape (move x y) (curves rest)))
          ((7 x y)
           (if (eqv? stroke 0) ""
               (path (whole-ellipse x y (/ thickness size 2) (/ thickness size 2)) stroke 0)))
          ((8 x y . rest) (apply shape (append (list (move x y)) (curves rest) '("Z"))))
          ((9 x y wanted align)
           ;; We say where the top of the text goes, but SVG wants the line it sits on. And
           ;; our size is the height of a whole line, where SVG's is the "em", which is
           ;; smaller. These two numbers convert between them, for the font Noto Sans.
           (let* ((tall (if (> wanted 0) wanted 13)) (em (* 0.734 tall)) (down (* 0.785 tall)))
             (string-concatenate
               (map (lambda (words i)
                      (format #f "<text transform=\"matrix(~a)\" font-family=\"Noto Sans, DejaVu Sans, sans-serif\" font-size=\"~a\" text-anchor=\"~a\"~a xml:space=\"preserve\">~a</text>\n"
                              (string-join
                                (append (map (lambda (i) (number->string (f64vector-ref matrix i))) (iota 4))
                                        (list (at x (+ y down (* i tall))))) " ")
                              (svg-number em)
                              (cond ((= align 0) "start") ((= align 1) "end") (else "middle"))
                              (svg-paint "fill" (if (eqv? fill 0) ink fill)) (svg-escape words)))
                    (string-split extra #\newline) (iota (+ 1 (string-count extra #\newline)))))))
          ((10 x y w h)
           (let* ((across (vector-ref extra 0)) (down (vector-ref extra 1)) (cells (vector-ref extra 2))
                  (cw (/ w (max 1 across))) (ch (/ h (max 1 down))))
             ;; The same rules as C++ uses on the screen (see `shade` in src/value.hpp).
             (define (shade c row)
               (let ((v (if (bytevector? cells) (min 1 (bytevector-u8-ref cells (+ c (* row across))))
                            (vector-ref cells (+ c (* row across))))))
                 (cond ((not v) 0) ((not (real? v)) 1) ((> v 0) (min v 1)) (else 0))))
             ;; Each run of cells with the same shade is one rectangle. Rectangles that share a
             ;; shade are all one path, so an ordinary grid is a single shape.
             (define paths (make-hash-table))    ; shade -> its rectangles, newest first
             (do ((row 0 (+ row 1))) ((= row down))
               (let next ((column 0))
                 (when (< column across)
                   (let* ((dark (shade column row))
                          (end (let loop ((c column)) (if (and (< c across) (= dark (shade c row))) (loop (+ c 1)) c))))
                     (when (> dark 0)
                       (hash-set! paths dark
                                  (append (reverse (box (+ x (* column cw)) (+ y (* row ch)) (* cw (- end column)) ch))
                                          (hash-ref paths dark '()))))
                     (next end)))))
             (string-concatenate
               (map (lambda (dark)
                      (let ((one (path (reverse (hash-ref paths dark)) (if (eqv? fill 0) ink fill) 0)))
                        (if (= dark 1) one (string-append "<g opacity=\"" (svg-number dark) "\">" one "</g>\n"))))
                    (sort (hash-map->list (lambda (dark _) dark) paths) <)))))
          (_ "")))))))      ; too few points to draw

(subject! "Drawing")
(document! 'drawing->svg
  "(drawing->svg drawing)"
  "The drawing as SVG text.")
(define (drawing->svg d)
  (unless (drawing? d) (error "drawing->svg: needs a drawing, not" d))
  (let ((w (svg-number (drawing-width d))) (h (svg-number (drawing-height d))))
    (string-append
      (format #f "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"~a\" height=\"~a\" viewBox=\"0 0 ~a ~a\">\n" w h w h)
      (string-concatenate (map shape->svg (drawing-shapes d)))
      "</svg>\n")))

(document! 'save-svg
  "(save-svg drawing \"name.svg\")"
  "Save a drawing as an SVG file, replacing any there already. Without a folder in its name, it goes where Glider was started. In the panel, (save-svg (value 'view-1) \"picture.svg\") saves what a view is showing.")
(define (save-svg d name)
  (unless (string? name) (error "save-svg: the file's name should be text, not" name))
  ;; Always .svg, so that a slip of the finger can't replace some other kind of file.
  (let* ((name (if (string-suffix-ci? ".svg" name) name (string-append name ".svg")))
         (folder (dirname name))
         (svg (drawing->svg d)))    ; before touching the file, in case of an error
    (unless (file-exists? folder) (mkdir folder))
    (call-with-output-file name (lambda (port) (display svg port)) #:encoding "UTF-8")
    name))

;; For C++: returns (error . #f) or (#f . name).
(define (glider-save-svg plain name)
  (attempt "svg" (lambda () (save-svg (plain->value plain) name))))

;;; Buffers are values. Each channel is packed into a private vector of floats.
;;; Editing a buffer makes a new value, so playing the old one is always safe.
(subject! "Audio buffers")
(define-record-type audio-buffer (%buffer rate channels) buffer?
  (rate buffer-rate) (channels channels-of))
(define (glider-buffer-parts plain)
  (let ((v (plain->value plain)))
    (and (buffer? v) (vector (buffer-rate v) (channels-of v)))))
(define (glider-make-buffer rate channels)
  (check-rate rate)
  (unless (and (vector? channels) (<= 1 (vector-length channels) 64)
               (every f32vector? (vector->list channels))
               (positive? (f32vector-length (vector-ref channels 0)))
               (every (lambda (c) (= (f32vector-length c) (f32vector-length (vector-ref channels 0))))
                      (vector->list channels)))
    (error "invalid audio channels"))
  (%buffer rate channels))
(define wav-reader #f)
(define (glider-install-wav-reader! reader) (set! wav-reader reader))
(document! 'buffer? "(buffer? value)" "Is this an audio buffer?")
(document! 'buffer-rate "(buffer-rate b)" "Frames per second in this buffer.")
(document! 'buffer-channels "(buffer-channels b)" "Number of channels, starting with the left.")
(define (buffer-channels b) (vector-length (channels-of b)))
(document! 'buffer-length "(buffer-length b)" "Number of frames in each channel.")
(define (buffer-length b) (f32vector-length (vector-ref (channels-of b) 0)))
(set-record-type-printer! audio-buffer
  (lambda (b port)
    (format port "#<buffer: ~a frames, ~a channels, ~a Hz>"
            (buffer-length b) (buffer-channels b) (buffer-rate b))))
(define (sample-number x)
  (unless (and (real? x) (finite? x) (<= (abs x) 3.4e38)) (error "expected a finite sample" x))
  (exact->inexact x))
(define (check-rate rate)
  (unless (and (real? rate) (<= 1 rate 1000000)) (error "invalid sample rate" rate)))
(document! 'buffer "(buffer samples [#:rate 48000])"
  "A list or vector of samples, or one per channel. For stereo try (buffer '((0 1 0) (0 -1 0))).")
(define* (buffer samples #:key (rate 48000))
  (define (row x) (if (vector? x) (vector->list x) x))
  (check-rate rate)
  (let* ((xs (row samples))
         (rows (if (and (pair? xs) (or (list? (car xs)) (vector? (car xs)))) (map row xs) (list xs))))
    (unless (and (<= 1 (length rows) 64) (pair? (car rows)) (every list? rows)
                 (every (lambda (r) (= (length r) (length (car rows)))) rows))
      (error "buffer expects nonempty channels of equal length"))
    (%buffer rate (list->vector (map (lambda (r) (list->f32vector (map sample-number r))) rows)))))
(document! 'buffer-build "(buffer-build frames function [#:rate 48000])"
  "Make a mono buffer by calling function with each frame number from 0. Try (buffer-build 256 (lambda (i) (sin (* tau (/ i 256))))).")
(define* (buffer-build frames f #:key (rate 48000))
  (check-rate rate)
  (unless (and (exact-integer? frames) (<= 1 frames 16777216)) (error "invalid buffer length" frames))
  (let ((v (make-f32vector frames)))
    (do ((i 0 (+ i 1))) ((= i frames) (%buffer rate (vector v)))
      (f32vector-set! v i (sample-number (f i))))))
(document! 'buffer-ref "(buffer-ref b frame [channel])" "Read one sample. Both indices start at zero.")
(define* (buffer-ref b frame #:optional (channel 0))
  (f32vector-ref (vector-ref (channels-of b) channel) frame))
(document! 'buffer->vector "(buffer->vector b [channel])"
  "Copy one channel into a vector, starting with channel 0. Use buffer-rate to keep the original rate when rebuilding.")
(define* (buffer->vector b #:optional (channel 0))
  (let* ((samples (vector-ref (channels-of b) channel)) (v (make-vector (buffer-length b))))
    (do ((i 0 (+ i 1))) ((= i (vector-length v)) v)
      (vector-set! v i (f32vector-ref samples i)))))
(document! 'vector->buffer "(vector->buffer samples [#:rate 48000])"
  "Make a mono buffer from a vector. For multiple channels pass a vector of vectors to buffer.")
(define* (vector->buffer samples #:key (rate 48000))
  (buffer-build (vector-length samples) (lambda (i) (vector-ref samples i)) #:rate rate))

(document! 'buffer-set "(buffer-set b frame value [channel])" "Return a buffer with one sample changed. The original stays the same.")
(define* (buffer-set b frame value #:optional (channel 0))
  (let* ((channels (vector-copy (channels-of b))) (v (bytevector-copy (vector-ref channels channel))))
    (f32vector-set! v frame (sample-number value))
    (vector-set! channels channel v)
    (%buffer (buffer-rate b) channels)))
(document! 'load-wav "(load-wav \"recordings/take.wav\")" "Load a WAV file as a buffer, keeping its channels and sample rate.")
(define (load-wav path)
  (unless (string? path) (error "load-wav expects a file name" path))
  (let ((b (wav-reader path))) (if (string? b) (error b path) b)))
(define (as-buffer v) (if (buffer? v) v (buffer v)))

;;; ---------------------------------------------------------------- sounds ---
;;; A sound is only a DESCRIPTION: (filter~ (osc~ 110) 800) makes no noise by itself. It's
;;; a small tree of parts, which you send to a `play` box, or out of a signal
;;; output of a box of your own (src/player.cpp).
;;; As with drawings, that makes it a value like any other, to be kept in a list, passed
;;; to a procedure or sent down a wire. And no Scheme runs while it's playing.
;;;
;;; Anywhere that takes a number takes a sound as well, to move it about:
;;;     (osc~ (+~ 220 (*~ 5 (osc~ 6))))      ; vibrato: 5 Hz either way, 6 times a second

;; A part has a kind, which is the name of a box, and inputs, ((name . value) ...).
(define-record-type part (make-part kind inputs) part? (kind part-kind) (inputs part-inputs))
;; A sound is one of a part's outputs. Most have only one. If the same sound is used in
;; two places it is still only one part, so it's only made once.
(define-record-type sound (make-sound part out) sound? (part sound-part) (out sound-out))
(define (called kind)
  (cond ((equal? kind "gain") "*~")
        ((equal? kind "sum") "+~")
        ((equal? kind "difference") "-~")
        (else (string-append kind "~"))))
(define (sound-name s) (called (part-kind (sound-part s))))
(set-record-type-printer! sound (lambda (s port) (format port "#<sound: ~a>" (sound-name s))))
(define-record-type stereo (make-stereo left right) stereo? (left stereo-left) (right stereo-right))
(set-record-type-printer! stereo (lambda (s port) (format port "#<stereo sound: ~a, ~a>"
                                                          (sound-name (stereo-left s)) (sound-name (stereo-right s)))))
(subject! "Sound")
(document! 'sound? "(sound? value)" "Is it a sound?")

(define (left-of v) (if (stereo? v) (stereo-left v) v))
(define (right-of v) (if (stereo? v) (stereo-right v) v))

;; Make a part. Inputs that are #f weren't given, and get their usual values. If any is in
;; stereo then so is the result: one part for each side.
(define (part-of kind . inputs)
  (let ((given (filter cdr inputs)))
    (for-each
      (lambda (input)
        (let ((v (cdr input)))
          (unless (or (and (equal? (car input) "data") (buffer? v)) (sound? v) (stereo? v) (symbol? v) (string? v) (and (real? v) (finite? v)))
            (error (format #f "~a: ~a should be a number or a sound, not" (called kind) (car input)) v))))
      given)
    (define (side pick) (make-sound (make-part kind (map (lambda (i) (cons (car i) (pick (cdr i)))) given)) 0))
    (if (any (lambda (i) (stereo? (cdr i))) given)
        (make-stereo (side left-of) (side right-of))
        (side identity))))

;; A signal input of whichever box this ends up in, by name. In a box of your own, that's
;; what the variable for each (in name signal) holds.
(define (signal-in name) (make-sound (make-part "input" (list (cons "name" name))) 0))
(document! 'pitch~ "pitch~" "The input called freq: the pitch, in Hz, that last arrived at the play box. (osc~ pitch~)")
(document! 'gate~ "gate~" "The input called gate: 1 while a note is held, and otherwise 0. Envelopes and drums listen to it unless you give them something else.")
(document! 'in~ "in~" "The sound arriving at the play box, in stereo: (reverb~ in~).")
(define pitch~ (signal-in "freq"))
(define gate~ (signal-in "gate"))
(define in~ (make-stereo (signal-in "left") (signal-in "right")))

;; What (emit output value) does for a signal output.
(define (sound-to-send v name)
  (cond ((sound? v) v)
        ((real? v) (part-of "sum" (cons "in" v)))
        ((stereo? v) (error (format #f "output \"~a\" is only one side, but this is in stereo. Use (sound (left right) ...), or left~~ and right~~:" name) v))
        (else (error (format #f "output \"~a\" sends a signal, but was given" name) v))))

(document! 'osc~
  "(osc~ freq [#:shape 'saw] [#:pulse 0.5])"
  "A steady tone, or if it's slow, something to move other things with. The shape is sine, triangle, saw, square, dark, slope, noise or pink.")
(define* (osc~ #:optional (freq 220) #:key shape pulse)
  (part-of "osc" (cons "freq" freq) (cons "shape" shape) (cons "pulse" pulse)))
(document! 'noise~ "(noise~ ['pink])" "A hiss. Pink is softer, more like the sea.")
(define* (noise~ #:optional (shape 'noise)) (part-of "osc" (cons "shape" shape)))
(document! 'harmonic~ "(harmonic~ freq weights)"
  "Add up to 32 harmonics. The first weight is the fundamental. Try (harmonic~ 220 '(0.6 0 0.2 0 0.12)).")
(define (harmonic~ freq weights)
  (part-of "harmonic" (cons "freq" freq) (cons "data" (as-buffer weights))))
(document! 'wavetable~ "(wavetable~ freq waves [morph])"
  "Play one cycle or morph across equal-length cycles. Each channel of a buffer is a cycle. Morph runs from 0 to 1.")
(define* (wavetable~ freq waves #:optional morph)
  (part-of "wavetable" (cons "freq" freq) (cons "morph" morph) (cons "data" (as-buffer waves))))
(define (buffer-output kind data . inputs)
  (let* ((b (as-buffer data)) (left (apply part-of kind (cons "data" b) inputs)))
    (if (= (buffer-channels b) 1) left (make-stereo left (make-sound (sound-part left) 1)))))
(document! 'sample~ "(sample~ b [#:speed 1] [#:mode 'once] [#:hit gate~])"
  "Play a buffer on arrival and retrigger it on hits. Use mode loop to repeat, or speed -1 to play backwards.")
(define* (sample~ b #:key speed mode (hit gate~))
  (buffer-output "sample" b (cons "speed" (left-of speed)) (cons "mode" mode) (cons "hit" (left-of hit))))
(document! 'read~ "(read~ b frame [#:mode 'clamp])"
  "Read at a fractional frame number, which can itself be a signal. Use mode loop to wrap around either end.")
(define* (read~ b frame #:key mode)
  (buffer-output "read" b (cons "frame" (left-of frame)) (cons "mode" mode)))
(document! 'slope~
  "(slope~ [rate] [#:mode 'loop] [#:gate gate~] [#:rise 0.5] [#:shape 0.5] [#:smooth 0.5] [#:out 'wave])"
  "A rising and falling wave at rate Hz (default 1). Modes loop and audio repeat, ad runs once per hit and ar sustains while held. Select wave, peak or end with #:out.")
(define* (slope~ #:optional rate #:key (mode 'loop) (gate gate~) rise shape smooth (out 'wave))
  (define n (case out ((wave) 0) ((peak) 1) ((end) 2) (else (error "slope~ expects wave, peak or end" out))))
  (define (pick s) (make-sound (sound-part s) n))
  (let ((s (part-of "slope" (cons "gate" gate) (cons "rate" rate) (cons "mode" mode)
                    (cons "rise" rise) (cons "shape" shape) (cons "smooth" smooth))))
    (if (stereo? s) (make-stereo (pick (left-of s)) (pick (right-of s))) (pick s))))
(document! 'samplehold~ "(samplehold~ sound [hit])"
  "Holds the input sample taken at each hit. Try (samplehold~ (wander~ 2) (slope~ 8 #:out 'end)). Uses gate~ by default.")
(define* (samplehold~ in #:optional (hit gate~))
  (part-of "samplehold" (cons "in" in) (cons "hit" hit)))
(document! 'follow~ "(follow~ sound [output])"
  "A signal following the level or brightness of a sound. Use (follow~ in~) for level or (follow~ in~ 'bright) for brightness.")
(define* (follow~ in #:optional (output 'level))
  (define n (case output ((level) 0) ((bright) 1) (else (error "follow~ expects level or bright" output))))
  (define (pick s) (make-sound (sound-part s) n))
  (let ((s (part-of "follow" (cons "in" in))))
    (if (stereo? s) (make-stereo (pick (left-of s)) (pick (right-of s))) (pick s))))
(document! 'onset~ "(onset~ sound)"
  "A pulse at the start of each detected note or hit. Try (kick~ (onset~ in~)).")
(define (onset~ in) (part-of "onset" (cons "in" in)))
(document! 'dust~ "(dust~ [density])" "Random clicks of varying height, averaging 8 per second. Try (resonator~ (dust~ 5) 330).")
(define* (dust~ #:optional density) (part-of "dust" (cons "density" density)))
(document! 'wander~ "(wander~ [rate])" "Glides between random values from -1 to 1, choosing a new target once a second by default.")
(define* (wander~ #:optional rate) (part-of "wander" (cons "rate" rate)))
(document! 'hold~ "(hold~ [rate])" "Holds each random value until the next step. Four steps per second by default.")
(define* (hold~ #:optional rate) (part-of "hold" (cons "rate" rate)))
(document! 'particle~
  "(particle~ [freq] [#:density 12] [#:spread 12] [#:q 100])"
  "Random pings around freq (880 Hz). Density is pings per second, spread is in semitones either way. Higher q rings longer.")
(define* (particle~ #:optional freq #:key density spread q)
  (part-of "particle" (cons "freq" freq) (cons "density" density) (cons "spread" spread) (cons "q" q)))
(document! 'resonator~
  "(resonator~ sound [freq] [#:structure 0.3] [#:bright 0.6] [#:decay 0.5] [#:position 0.2])"
  "Set a body ringing at freq (220 Hz). Structure goes from bells through strings to metal plates. Position moves the pickup.")
(define* (resonator~ in #:optional freq #:key structure bright decay position)
  (part-of "resonator" (cons "in" in) (cons "freq" freq) (cons "structure" structure)
           (cons "bright" bright) (cons "decay" decay) (cons "position" position)))
(document! 'fold~ "(fold~ sound [amount] [#:curve 'smooth])"
  "Folds peaks back on themselves. Try (fold~ (osc~ 110 #:shape 'sine) 0.4 #:curve 'analog).")
(define* (fold~ in #:optional amount #:key curve)
  (part-of "fold" (cons "in" in) (cons "amount" amount) (cons "curve" curve)))
(document! 'lpg~ "(lpg~ sound [hit] [#:decay 0.5] [#:colour 0.5])"
  "Each hit opens a low-pass gate, then the sound fades and darkens. Uses gate~ unless given a trigger signal.")
(define* (lpg~ in #:optional (hit gate~) #:key decay colour)
  (part-of "lpg" (cons "in" in) (cons "hit" hit) (cons "decay" decay) (cons "colour" colour)))
(document! 'chorus~ "(chorus~ sound [#:amount 0.5] [#:depth 0.5])"
  "Adds gently detuned copies in stereo. Depth controls the pitch sweep.")
(define* (chorus~ in #:key amount depth)
  (let ((left (part-of "chorus" (cons "left" (left-of in)) (cons "right" (and (stereo? in) (stereo-right in)))
                       (cons "amount" (left-of amount)) (cons "depth" (left-of depth)))))
    (make-stereo left (make-sound (sound-part left) 1))))
(document! 'pluck~
  "(pluck~ [pitch~] [#:decay 0.7] [#:bright 0.5])"
  "Plucked strings, played by each number that arrives at an input. Up to eight ring at once.")
(define* (pluck~ #:optional (notes pitch~) #:key decay bright)
  (part-of "pluck" (cons "freq" notes) (cons "decay" decay) (cons "bright" bright)))
(document! 'kick~
  "(kick~ [hit] [#:freq 50] [#:tone 0.5] [#:decay 0.5] [#:punch 0.5])"
  "A bass drum, hit by gate~, or by any signal that jumps above 0.5: (kick~ (osc~ 2 #:shape 'square)).")
(define* (kick~ #:optional (hit gate~) #:key freq tone decay punch)
  (part-of "kick" (cons "hit" hit) (cons "freq" freq) (cons "tone" tone) (cons "decay" decay) (cons "punch" punch)))
(document! 'snare~
  "(snare~ [hit] [#:freq 180] [#:tone 0.5] [#:decay 0.5] [#:snappy 0.6])"
  "A snare drum. See kick~.")
(define* (snare~ #:optional (hit gate~) #:key freq tone decay snappy)
  (part-of "snare" (cons "hit" hit) (cons "freq" freq) (cons "tone" tone) (cons "decay" decay) (cons "snappy" snappy)))
(document! 'hihat~
  "(hihat~ [hit] [#:freq 400] [#:tone 0.6] [#:decay 0.3] [#:noisy 0.2])"
  "A hi-hat. See kick~.")
(define* (hihat~ #:optional (hit gate~) #:key freq tone decay noisy)
  (part-of "hihat" (cons "hit" hit) (cons "freq" freq) (cons "tone" tone) (cons "decay" decay) (cons "noisy" noisy)))
(document! 'envelope~
  "(envelope~ [gate] [#:attack 0.005] [#:decay 0.2] [#:sustain 0.5] [#:release 0.3])"
  "Rises and falls from 0 to 1 for each note. Multiply by it: (*~ (osc~ pitch~) (envelope~)).")
(define* (envelope~ #:optional (gate gate~) #:key attack decay sustain release)
  (part-of "envelope" (cons "gate" gate) (cons "attack" attack) (cons "decay" decay) (cons "sustain" sustain) (cons "release" release)))
(document! 'filter~
  "(filter~ sound cutoff [resonance] [#:kind 'low])"
  "Takes away what's above the cutoff, in Hz. Resonance is 0 to 1. The kind is low, high, band, moog or ms-20.")
(define* (filter~ in #:optional cutoff resonance #:key kind)
  (part-of "filter" (cons "in" in) (cons "cutoff" cutoff) (cons "resonance" resonance) (cons "kind" kind)))
(document! 'clip~
  "(clip~ sound [drive])"
  "Rounds off anything louder than 1. The drive turns it up first, for a warm distortion.")
(define* (clip~ in #:optional drive) (part-of "clip" (cons "in" in) (cons "drive" drive)))
(document! 'limit~ "(limit~ signal low high)" "Keeps a signal between two values.")
(define (limit~ in low high) (part-of "limit" (cons "in" in) (cons "low" low) (cons "high" high)))
(document! 'delay~
  "(delay~ sound seconds [feedback] [#:amount 0.5] [#:dry 1] [#:tone 1])"
  "Echoes. Use #:dry 0 for the echoes alone, and a lower tone to make each duller than the last.")
(define* (delay~ in #:optional time feedback #:key amount dry tone)
  (part-of "delay" (cons "in" in) (cons "time" time) (cons "feedback" feedback) (cons "amount" amount) (cons "dry" dry) (cons "tone" tone)))
(document! 'compressor~
  "(compressor~ sound [#:threshold -12] [#:ratio 4] [#:attack 0.002] [#:release 0.15] [#:makeup 0] [#:knee 'hard] [#:sidechain sound] [#:out 'out])"
  "Turns down sounds above threshold. Threshold and makeup are in dB, attack and release in seconds. Knee can be hard or soft. Use a sidechain to control one sound with another, or #:out 'reduction for the dB taken off.")
(define* (compressor~ in #:key threshold ratio attack release makeup knee sidechain (out 'out))
  (define n (case out ((out) 0) ((reduction) 1) (else (error "compressor~ expects out or reduction" out))))
  (define (pick s) (make-sound (sound-part s) n))
  (when (and sidechain (not (or (sound? sidechain) (stereo? sidechain))))
    (error "compressor~ sidechain expects a sound" sidechain))
  (let ((s (part-of "compressor" (cons "in" in) (cons "sidechain" sidechain)
                    (cons "threshold" threshold) (cons "ratio" ratio) (cons "attack" attack)
                    (cons "release" release) (cons "makeup" makeup) (cons "knee" knee))))
    (if (stereo? s) (make-stereo (pick (left-of s)) (pick (right-of s))) (pick s))))
(document! 'shift~ "(shift~ sound [semitones] [#:size 0.8])"
  "Transpose a live sound without changing its tempo. The default is up an octave. Try (shift~ in~ -12) for an octave down. Size controls the delay window from 0 to 1.")
(define* (shift~ in #:optional semitones #:key size)
  (part-of "shift" (cons "in" in) (cons "semitones" semitones) (cons "size" size)))
(document! 'decimate~ "(decimate~ sound [rate])"
  "Hold samples at a lower rate in Hz (default 8000). Try (decimate~ (wander~ 1) 6) for stepped modulation. At 48000 the signal is unchanged.")
(define* (decimate~ in #:optional rate)
  (part-of "decimate" (cons "in" in) (cons "rate" rate)))
(document! 'reverb~
  "(reverb~ sound [#:amount 0.3] [#:decay 0.7] [#:bright 0.6] [#:size 'large])"
  "The sound of a room, in stereo. The size is large or small.")
(define* (reverb~ in #:key amount decay bright size)
  (let ((part (sound-part (part-of "reverb" (cons "left" (left-of in)) (cons "right" (and (stereo? in) (stereo-right in)))
                                   (cons "amount" amount) (cons "decay" decay) (cons "bright" bright) (cons "size" size)))))
    (make-stereo (make-sound part 0) (make-sound part 1))))
(document! 'chaos~
  "(chaos~ rate)"
  "A list of three signals that wander from about -1 to 1 and never repeat. The rate is roughly how many times a second they go round: try 0.01.")
(define* (chaos~ #:optional (rate 0.1))
  (let ((part (sound-part (part-of "chaos" (cons "rate" rate)))))
    (map (lambda (out) (make-sound part out)) '(0 1 2))))

;;; Arithmetic. With nothing but numbers these are the same as + - and *.
(document! '+~ "(+~ a b ...)" "Adds sounds, or numbers. Adding sounds together mixes them.")
(define (+~ . all)
  (let ((sounds (remove real? all)) (numbers (filter real? all)))
    (cond ((null? sounds) (apply + numbers))
          ((and (null? numbers) (null? (cdr sounds))) (car sounds))
          ;; The number stays even if it's 0, so that a slider passing through 0 doesn't
          ;; change what the description is made of.
          (else (apply part-of "sum" (cons "in" (apply + numbers)) (map (lambda (s) (cons "in" s)) (no-repeats sounds)))))))
;; There can only be one wire between the same two places. So if a sound is added to itself,
;; send the second by another route.
(define (no-repeats sounds)
  (let loop ((sounds sounds) (seen '()))
    (if (null? sounds) '()
        (let ((s (car sounds)))
          (cons (if (memq s seen) (part-of "gain" (cons "in" s) (cons "gain" 1)) s)
                (loop (cdr sounds) (cons s seen)))))))
(document! '*~ "(*~ a b ...)" "Multiplies sounds, or numbers. (*~ 0.5 sound) makes it half as loud.")
(define (*~ . all)
  (let ((sounds (remove real? all)) (numbers (filter real? all)))
    (cond ((null? sounds) (apply * numbers))
          ((and (null? numbers) (null? (cdr sounds))) (car sounds))
          (else
           (fold (lambda (s so-far) (part-of "gain" (cons "in" so-far) (cons "gain" s)))
                 (if (null? numbers) (car sounds) (part-of "gain" (cons "in" (car sounds)) (cons "gain" (apply * numbers))))
                 (cdr sounds))))))
(document! '-~ "(-~ a b ...)" "Subtracts sounds, or numbers. With only one, turns it upside down.")
(define (-~ a . others)
  (if (null? others) (*~ -1 a) (apply +~ a (map (lambda (s) (*~ -1 s)) others))))

(document! 'stereo~ "(stereo~ left right)" "Two sounds side by side. Filters and so on then work on each.")
(define (stereo~ left right)
  (define (check s) (if (real? s) (part-of "sum" (cons "in" s)) (left-of s)))
  (make-stereo (check left) (check right)))
(document! 'pan~ "(pan~ sound position)" "Puts a sound somewhere from -1, the left, to 1, the right. The position can be a slow sound, to make it wander.")
(define (pan~ in position)
  (if (real? position)
      ;; Loudness goes by the square of the size, so these keep it the same wherever it is.
      (let ((p (clamp position -1 1)))
        (make-stereo (*~ (left-of in) (sqrt (- 1 p))) (*~ (right-of in) (sqrt (+ 1 p)))))
      (let* ((side (lambda (in) (part-of "pan" (cons "in" in) (cons "position" (left-of position)))))
             (left (side (left-of in)))
             (right (if (stereo? in) (side (right-of in)) left)))
        (make-stereo left (make-sound (sound-part right) 1)))))
(document! 'scale~ "(scale~ signal low high)" "Stretches a signal that goes from -1 to 1 so that it goes from low to high: (filter~ x (scale~ (osc~ 0.2) 200 2000)).")
(define (scale~ in low high) (part-of "scale" (cons "in" in) (cons "low" low) (cons "high" high)))
(document! 'smooth~ "(smooth~ signal seconds)" "Turns jumps into slides: (osc~ (smooth~ pitch~ 0.1)) glides from note to note.")
(define* (smooth~ in #:optional seconds) (part-of "smooth" (cons "in" in) (cons "seconds" seconds)))
(document! 'crossfade~ "(crossfade~ a b position)" "From all of a, when the position is 0, to all of b, when it's 1.")
(define* (crossfade~ a b #:optional position) (part-of "crossfade" (cons "a" a) (cons "b" b) (cons "position" position)))
(document! 'left~ "(left~ sound)" "The left side of a stereo sound.")
(document! 'right~ "(right~ sound)" "The right side of a stereo sound.")
(define left~ left-of)
(define right~ right-of)
;; For C++: turn sounds into a list of parts, given the names of the outputs they're for and
;; a value for each. (Or only one, if it's a stereo sound for two outputs.) Returns
;; (error . #(outputs parts)), or (#f . #f) if there are no sounds there. Player::play in
;; player.cpp says what's in the lists.
;;
;; Each part is named after its place in the tree, such as "left/filter:in0/osc". So when a
;; new description arrives, C++ can tell which parts it already has.
(define (glider-sound-plan names plains)
  (define seen (make-hash-table))
  (define parts '())
  (define count 0)
  (define (source s place)
    (let ((part (sound-part s)))
      (if (equal? (part-kind part) "input")
          (cons (cdar (part-inputs part)) 0)
          (cons (visit! part place) (sound-out s)))))
  (define (visit! part place)
    (or (hashq-ref seen part)
        (let* ((kind (part-kind part))
               (place (string-append place "/" kind))
               (inputs
                (map (lambda (input n)
                       (let ((name (car input)) (v (cdr input)))
                         (cons name
                               (cond ((sound? v) (source v (format #f "~a:~a~a" place name n)))
                                     ((buffer? v) (value->plain v))
                                     ((symbol? v) (symbol->string v))
                                     ((real? v) (exact->inexact v))
                                     (else v)))))
                     (part-inputs part) (iota (length (part-inputs part))))))
          (when (>= count 1000) (error "that's more than 1000 parts in one sound"))
          (hashq-set! seen part count)
          (set! count (+ count 1))
          (set! parts (cons (cons* place kind inputs) parts))
          (- count 1))))
  (attempt "sound"
    (lambda ()
      (let* ((sounds (map plain->value plains))
             (sounds (if (< (length sounds) (length names)) (list (left-of (car sounds)) (right-of (car sounds))) sounds)))
        (and (any sound? sounds)
             (let ((outputs (map (lambda (name s) (and (sound? s) (source s name))) names sounds)))
               (vector outputs (reverse parts))))))))

;;; --------------------------------------------------------- the `box` macro ---
;;;
;;; A macro is a procedure that runs while the code is being compiled: it is given
;;; the source text of (box ...) and returns the source text to use instead. So
;;; you can write a tidy description, and this turns it into the plumbing.
;;;
;;; The result is a `definition`, which includes a procedure that makes one box.
;;; Every (in ...), (setting ...) and (state ...) becomes a local variable inside
;;; that procedure, so each box on the canvas has its own private set. (A procedure
;;; carrying variables around with it like this is called a "closure".)
;;;
;;; Nobody has to write (box ...) themselves. In a notebook or a library file, (in ...),
;;; (on ...) and the rest are written on their own, and we gather them up and put the
;;; `box` round them. For a notebook it starts with #:page, which means that the names are
;;; already variables of the page, where every cell can see them, so don't make private
;;; ones. listener.scm makes them, as each cell runs.

(define-record-type definition
  (make-definition about inputs outputs settings face? mouse? maker)
  definition?
  (about definition-about)         ; what the box is for, or ""
  (inputs definition-inputs)       ; ((name type triggers? about knob) ...), where knob is
                                   ; the start value of a signal, or #f
  (outputs definition-outputs)     ; ((name type flow about) ...)
  (settings definition-settings)   ; ((name default shown? about) ...)
  (face? definition-face?)
  (mouse? definition-mouse?)
  (maker definition-maker))

(define %types '(any bang number text list grid drawing signal))

(subject! "Making a box")
(document! 'box
  "(box clause ...)"
  "An older way to write a file in library/, still understood. There's no need for it: write (in ...), (out ...), (on ...) and so on by themselves, as in a notebook. Try (source 'life) for an example.")
(define-syntax box
  (lambda (whole)
    (define (complain message where) (syntax-violation 'box message where))
    (define (head clause)
      (syntax-case clause ()
        ((word . _) (identifier? #'word) (syntax->datum #'word))
        (_ #f)))
    (define (items clause)
      (syntax-case clause () ((item ...) #'(item ...)) (_ (complain "odd brackets" clause))))
    (define (has-word? syntaxes word) (any (lambda (s) (eq? (syntax->datum s) word)) syntaxes))
    (define (check-type type clause)
      (unless (memq (syntax->datum type) %types)
        (complain "the type must be any, bang, number, text, list, grid, drawing or signal" clause)))
    ;; Give each item its position: (a b) -> ((0 . a) (1 . b))
    (define (number-from start syntaxes) (map cons (iota (length syntaxes) start) syntaxes))
    (define (name-string id) (symbol->string (syntax->datum id)))
    (define (words? s) (string? (syntax->datum s)))   ; a string written in the file

    (syntax-case whole ()
      ((_ clause ...)
       (let* ((given #'(clause ...))
              (page? (and (pair? given) (eq? (syntax->datum (car given)) #:page)))
              (clauses (if page? (cdr given) given))
              (all-of (lambda (word) (filter (lambda (c) (eq? (head c) word)) clauses)))
              ;; Every body given for e.g. on-wake, joined end to end.
              (bodies (lambda (word) (append-map (lambda (c) (cdr (items c))) (all-of word))))

              ;; 1. Reject anything we don't recognise, with a helpful message.
              (checked (for-each
                  (lambda (c)
                    (unless (memq (head c) '(doc in out setting state on on-input on-start on-wake
                                             on-press on-drag on-release face sound
                                             define define* define-syntax define-syntax-rule
                                             define-values define-inlinable define-record-type))
                      (complain "expected (doc ...), (in ...), (out ...), (setting ...), (state ...), (on ...), (on-input ...), (on-start ...), (on-wake ...), (on-press ...), (on-drag ...), (on-release ...), (face ...), (sound ...) or (define ...)" c)))
                  clauses))

              ;; 2. Ports and settings, each taken apart into (name type extra about).
              ;;    A lone string after an input's type is its description, except
              ;;    for a text input, where it must be the start value.
              (ins (map (lambda (c)
                          (define (input name type start about)
                            (check-type type c)
                            (when (and (eq? (syntax->datum type) 'signal) (syntax->datum start) (not (real? (syntax->datum start))))
                              (complain "the start value of a signal must be a number" c))
                            (list name type start about))
                          (syntax-case c ()
                            ((_ name type) (identifier? #'name) (input #'name #'type #'#f #'""))
                            ((_ name type about) (and (identifier? #'name) (words? #'about) (not (eq? (syntax->datum #'type) 'text)))
                             (input #'name #'type #'#f #'about))
                            ((_ name type start) (identifier? #'name) (input #'name #'type #'start #'""))
                            ((_ name type start about) (and (identifier? #'name) (words? #'about))
                             (input #'name #'type #'start #'about))
                            (_ (complain "should look like (in name type), optionally with a start value and then a \"description\"" c))))
                        (all-of 'in)))
              (outs (map (lambda (c)
                           (define (output name type flow about) (check-type type c) (list name type flow about))
                           (define (flow? s) (memq (syntax->datum s) '(event value)))
                           (syntax-case c ()
                             ((_ name type) (identifier? #'name) (output #'name #'type #'auto #'""))
                             ((_ name type flow) (and (identifier? #'name) (flow? #'flow)) (output #'name #'type #'flow #'""))
                             ((_ name type about) (and (identifier? #'name) (words? #'about)) (output #'name #'type #'auto #'about))
                             ((_ name type flow about) (and (identifier? #'name) (flow? #'flow) (words? #'about))
                              (output #'name #'type #'flow #'about))
                             (_ (complain "should look like (out name type), optionally with event or value and then a \"description\"" c))))
                         (all-of 'out)))
              (settings (map (lambda (c)
                               (define (hidden? s) (eq? (syntax->datum s) 'hidden))
                               (syntax-case c ()
                                 ((_ name start) (identifier? #'name) (list #'name #'start #'#t #'""))
                                 ((_ name start word) (and (identifier? #'name) (hidden? #'word)) (list #'name #'start #'#f #'""))
                                 ((_ name start about) (and (identifier? #'name) (words? #'about)) (list #'name #'start #'#t #'about))
                                 ((_ name start word about) (and (identifier? #'name) (hidden? #'word) (words? #'about))
                                  (list #'name #'start #'#f #'about))
                                 (_ (complain "should look like (setting name start-value), optionally with hidden and then a \"description\"" c))))
                             (all-of 'setting)))
              (about (syntax-case (all-of 'doc) ()
                       (() #'"")
                       (((_ words)) (words? #'words) #'words)
                       (_ (complain "there should be one (doc ...), holding one string" (car (all-of 'doc))))))
              (states (map (lambda (c)
                             (syntax-case c ()
                               ((_ name start) (identifier? #'name) #'name)
                               (_ (complain "should look like (state name start-value)" c))))
                           (all-of 'state)))

              ;; 3. Inputs are numbered from 0 and settings carry on after them.
              (watched (number-from 0 (append (map car ins) (map car settings))))
              (index-of (lambda (id clause)
                          (or (any (lambda (w) (and (eq? (syntax->datum (cdr w)) (syntax->datum id)) (car w))) watched)
                              (complain "not an input or setting of this box" id))))
              (ons (map (lambda (c)
                          (syntax-case c ()
                            ((_ (name ...) body0 body ...)
                             (cons (map (lambda (n) (index-of n c)) #'(name ...)) #'(body0 body ...)))
                            ((_ name body0 body ...) (identifier? #'name)
                             (cons (list (index-of #'name c)) #'(body0 body ...)))
                            (_ (complain "should look like (on name do-something ...)" c))))
                        (all-of 'on)))
              (input-count (length ins))
              (signal? (lambda (port) (eq? (syntax->datum (cadr port)) 'signal)))

              ;; Sounds: (sound output what-to-play) or (sound (left right) what-to-play).
              ;; Each is turned into an emit, which happens again after anything changes.
              (sounds (map (lambda (c)
                             (define (check id)
                               (unless (any (lambda (o) (and (signal? o) (eq? (syntax->datum (car o)) (syntax->datum id)))) outs)
                                 (complain "sound: not a signal output of this box" id)))
                             (syntax-case c ()
                               ((_ (left right) body0 body ...)
                                (begin
                                  (check #'left)
                                  (check #'right)
                                  #'(let ((both (let () body0 body ...)))
                                      (emit left (left-of both))
                                      (emit right (right-of both)))))
                               ((_ out body0 body ...) (identifier? #'out)
                                (begin (check #'out) #'(emit out (let () body0 body ...))))
                               (_ (complain "should look like (sound output what-to-play) or (sound (left right) what-to-play)" c))))
                           (all-of 'sound)))
              (on-input (bodies 'on-input))
              ;; An input runs the box if something is listening for it.
              (triggers? (lambda (index)
                           (or (pair? on-input) (pair? sounds) (signal? (list-ref ins index))
                               (any (lambda (o) (memv index (car o))) ons))))

              ;; 4. Mouse handlers: (on-press (x y) ...).
              (mouse-body
               (lambda (word)
                 (map (lambda (c)
                        (syntax-case c ()
                          ((_ (x y) body0 body ...)
                           #'(let ((x mouse-x) (y mouse-y)) body0 body ...))
                          (_ (complain "should look like (on-press (x y) do-something ...)" c))))
                      (all-of word)))))

         ;; 5. Two things can't share a name.
         (let loop ((names (map syntax->datum (append (map cdr watched) (map car outs) states)))
                    (ids (append (map cdr watched) (map car outs) states)))
           (unless (null? names)
             (when (memq (car names) (cdr names))
               (complain "this name is used twice; every input, output, setting and state needs its own" (car ids)))
             (loop (cdr names) (cdr ids))))

         (for-each
           (lambda (i n)
             (when (and (signal? i) (any (lambda (o) (memv n (car o))) ons))
               (complain "a signal flows all the time, so (on ...) can't wait for it" (car i))))
           ins (iota input-count))
         (when (or (> (length (filter signal? ins)) 8) (> (length (filter signal? outs)) 8))
           (complain "a box can have up to 8 signal inputs and 8 signal outputs" whole))
         (when (> (length (all-of 'face)) 1) (complain "only one (face ...) is allowed" whole))

         ;; 6. Put it all together. #` starts a template, #, drops a value into it,
         ;;    and #,@ drops in a whole list of them.
         (with-syntax
             ((((in-name in-type in-start in-about) ...)
               (map (lambda (i)
                      (if (signal? i) (list (car i) (cadr i) #`(signal-in #,(name-string (car i))) (cadddr i)) i))
                    ins))
              (about about)
              ((in-info ...) (map (lambda (n i) #`(#,(name-string (car i)) #,(cadr i) #,(if (triggers? n) #'#t #'#f) #,(cadddr i) #,(if (signal? i) (caddr i) #'#f)))
                                  (iota input-count) ins))
              ((out-info ...) (map (lambda (o) #`(#,(name-string (car o)) #,(cadr o) #,(caddr o) #,(cadddr o))) outs))
              (((set-name set-start set-shown set-about) ...) settings)
              ((set-string ...) (map (lambda (s) (name-string (car s))) settings))
              ((set-position ...) (iota (length settings)))
              ((watched-index ...) (map car watched))
              ((watched-name ...) (map cdr watched))
              ((state-name ...) states)
              ;; Settings come before these, so a state can depend on a setting.
              ((inner ...) (filter-map (lambda (c)
                                         (case (head c)
                                           ((state) (syntax-case c () ((_ name start) #'(define name start))))
                                           ((define define* define-syntax define-syntax-rule define-values
                                              define-inlinable define-record-type) c)
                                           (else #f)))
                                       clauses))
              ((out-define ...) (map (lambda (n o)
                                       #`(define #,(car o) (make-output #,n #,(name-string (car o)) '#,(cadr o))))
                                     (iota (length outs)) outs))
              ((on-code ...) (map (lambda (o)
                                    #`(when (any (lambda (i) (memv i '#,(car o))) arrived) (let () #,@(cdr o))))
                                  ons))
              (on-input-code (if (null? on-input) #'#f
                                 #`(when (any (lambda (i) (< i #,input-count)) arrived) (let () #,@on-input))))
              ((sound-code ...) sounds)
              ((start ...) (bodies 'on-start))
              ((wake ...) (bodies 'on-wake))
              ((press ...) (mouse-body 'on-press))
              ((drag ...) (mouse-body 'on-drag))
              ((release ...) (mouse-body 'on-release))
              (has-face (if (null? (all-of 'face)) #'#f #'#t))
              (has-mouse (if (every null? (map all-of '(on-press on-drag on-release))) #'#f #'#t))
              ((face ...) (if (null? (all-of 'face)) #'()
                              (syntax-case (car (all-of 'face)) ()
                                ((_ width height body ...) #'((set-face-size! width height) body ...))
                                (_ (complain "should look like (face width height draw-something ...)" (car (all-of 'face))))))))
          (with-syntax
              (((setup ...)
                (if page?
                    #'((set! set-name (list-ref saved-settings set-position)) ...)
                    #'((define in-name in-start) ...
                       (define set-name (list-ref saved-settings set-position)) ...
                       out-define ...
                       inner ...)))
               ;; The page looks after its own states.
               ((carried ...) (if page? #'() #'(state-name ...))))
           #'(make-definition
              about
              '(in-info ...)
              '(out-info ...)
              (list (list set-string set-start set-shown set-about) ...)
              has-face has-mouse
              (lambda (saved-settings)
                setup ...
                (vector
                 ;; 0: store a value in an input or setting
                 (lambda (index value)
                   (case index ((watched-index) (set! watched-name value)) ... (else #f)))
                 ;; 1: what are the settings now?
                 (lambda () (list set-name ...))
                 ;; 2: how to read and replace each state, by name
                 (list (list 'carried (lambda () carried) (lambda (v) (set! carried v))) ...)
                 ;; 3 to 6: the handlers
                 (lambda (arrived) on-code ... on-input-code #t)
                 (lambda () (let () start ... #t))
                 (lambda () (let () wake ... #t))
                 (lambda (kind mouse-x mouse-y)
                   (case kind
                     ((0) press ... #t)
                     ((1) drag ... #t)
                     ((2) release ... #t)))
                 ;; 7: draw the face
                 (lambda () (let () face ... #t))
                 ;; 8: describe the sound
                 (lambda () sound-code ... #t)))))))))))

;;; ---------------------------------------------------------- called from C++ ---
;;; None of these may ever let an error escape, so each reports it as a value.

(define *file* "")   ; the box file being run, for finding line numbers

;; Which line of the box's own file went wrong? Look back through the calls in
;; progress for the first one that came from it. Only the nearest 60 are searched,
;; as runaway recursion can leave a million. For a notebook, *file* is "cell:", and the code
;; came from places called "cell:7" and so on. Then we say which, as "cell:7:LINE:0: ".
(define (line-in-progress)
  (let* ((stack (make-stack #t)) (depth (min 60 (stack-length stack))))
    (let loop ((i 0))
      (and (< i depth)
           (let ((source (frame-source (stack-ref stack i))))
             (cond ((not (and source (string? (source:file source)))) (loop (+ i 1)))
                   ((equal? (source:file source) *file*) (format #f "line ~a: " (+ 1 (source:line source))))
                   ((and (string=? *file* "cell:") (string-prefix? *file* (source:file source)))
                    (format #f "~a:~a:0: " (source:file source) (+ 1 (source:line source))))
                   (else (loop (+ i 1)))))))))

(define (explain key args line)
  (let ((message
         (case key
           ((glider-stop) "took too long, so it was stopped")
           ((glider-deep) "called itself too many times")
           ((quit) "to leave Glider, close its window")
           (else (string-trim-both
                  (call-with-output-string (lambda (port) (print-exception port #f key args))))))))
    ;; Errors found while reading or compiling already say where they are.
    (if line (string-append line message) message)))

;; Run (thunk). Returns (#f . result), or (message . #f) if it went wrong, or
;; (message . stopped) if it had to be stopped.
(define (attempt file thunk)
  (let ((line #f))
    (set! *file* file)
    (catch #t
      (lambda ()
        (cons #f (call-with-stack-overflow-handler
                  2000000                  ; in 8-byte words, so 16 MB
                  thunk
                  (lambda () (throw 'glider-deep)))))
      (lambda (key . args)
        (cons (explain key args line) (if (eq? key 'glider-stop) 'stopped #f)))
      ;; This last one runs BEFORE the stack is abandoned, while we can still see
      ;; where we were.
      (lambda (key . args) (set! line (line-in-progress))))))

;; Read a document file: data only, never run. #f if the brackets are wrong.
(define (glider-read string)
  (catch #t (lambda () (call-with-input-string string read)) (lambda _ #f)))
(define (glider-write data) (object->string data))

;; What C++ needs to know about a definition. read_definition in script.cpp reads this.
(define (box-parts d)
  (vector d (definition-inputs d) (definition-outputs d)
          (map (lambda (s) (list (car s) (value->plain (cadr s)) (caddr s) (cadddr s)))
               (definition-settings d))
          (definition-face? d) (definition-mouse? d) (definition-about d)))
;;; A page, whether it's a notebook or a file in library/, is a mixture of ordinary Scheme
;;; and DECLARATIONS, which say what sort of box it is.

(define %declarations '(doc in out setting state on on-input on-start on-wake on-press on-drag on-release face sound))
(define (glider-declaration? form)
  (match form
    ;; `in` is also the latest value to arrive, and it could be a procedure. So (in 5) is
    ;; a call, and (in freq number) a declaration.
    (((or 'in 'out) (? symbol?) _ . _) #t)
    (((or 'in 'out) . _) #f)
    (((? symbol? word) _ . _) (and (memq word %declarations) #t))
    (_ #f)))
(define (declaration? form) (glider-declaration? (syntax->datum form)))

;; Guile 3.0.12 has a bug: if the text ends in a ; comment with no new line after it, the
;; reader hands back a stray #t instead of saying it has reached the end. So we add one.
(define (open-source text) (open-input-string (string-append text "\n")))

;; Read every form in some text, noting which line of `file` each came from. If there's a
;; (box ...) round some of them, take it off.
(define (glider-read-page text file)
  (let ((port (open-source text)))
    (set-port-filename! port file)
    (let loop ((forms '()))
      (let ((form (read-syntax port)))
        (if (eof-object? form)
            (reverse forms)
            (loop (syntax-case form ()
                    ((word clause ...) (eq? (syntax->datum #'word) 'box) (append (reverse #'(clause ...)) forms))
                    (_ (cons form forms)))))))))

;; Make a notebook's declarations into a box. The other names on the page are in `module`.
;; (#' makes sure that `box` is ours, even if the page has a `box` of its own.)
(define (glider-page-parts module declarations)
  (box-parts (compile (cons* #'box #:page declarations) #:env module #:warning-level 0)))

;; Compile a library file. Each file gets a module (a private set of names) of its own, so
;; two files can both have a helper called "step".
;;
;; Many boxes can be made from one file, and a helper may use that box's own settings and
;; states. So everything goes inside the box, and each box has its own of everything.
(define (glider-load file source)
  (attempt file
    (lambda ()
      (let* ((module (make-fresh-user-module))
             (run (lambda (form) (compile form #:env module #:warning-level 0)))
             (forms (begin
                      (for-each (lambda (name) (module-use! module (resolve-interface name)))
                                '((rnrs bytevectors) (srfi srfi-1) (ice-9 match) (glider)))
                      (glider-read-page source file)))
             (import? (lambda (form) (match (syntax->datum form) (('use-modules . _) #t) (_ #f)))))
        (when (null? forms) (error "there's nothing in this file yet"))
        (for-each run (filter import? forms))
        (box-parts (run (cons #'box (remove import? forms))))))))

(define (glider-new file definition settings)
  (attempt file (lambda () ((definition-maker definition) (map plain->value settings)))))

;; After an edit: give the new box the old one's state, matched up by name.
(define (glider-carry file old new)
  (attempt file
    (lambda ()
      (for-each (match-lambda
                  ((name _ put!)
                   (let ((before (assq name (vector-ref old 2))))
                     (when before (put! ((cadr before)))))))
                (vector-ref new 2)))))

;; Get ready to run something, and afterwards, ask what it sent (oldest first).
;; `wake-in` works in a box, but not in an ordinary notebook cell. This says which is running.
(define *in-box* #f)
(define (glider-in-box?) *in-box*)
(define (start-run! time)
  (set! *in-box* #f)
  (set! *now* time)
  (set! *emits* '())
  (set! *pen* #f)
  (set! *wake* #f))
(define (emitted) (reverse *emits*))

;; Run one handler. `news` is ((index . value) ...) to store first; `arrived` lists
;; the indexes that should trigger something.
;; Returns #(error stopped? emits wake-time settings).
(define (glider-run file instance operation news arrived time x y)
  (start-run! time)
  (set! *in-box* #t)
  (let ((result
         (attempt file
           (lambda ()
             (for-each (lambda (n) ((vector-ref instance 0) (car n) (plain->value (cdr n)))) news)
             (case operation
               ((0) ((vector-ref instance 3) arrived))
               ((1) ((vector-ref instance 4)))
               ((2) ((vector-ref instance 5)))
               ((3 4 5) ((vector-ref instance 6) (- operation 3) x y)))
             ((vector-ref instance 8))   ; the sound may depend on anything that just changed
             ;; Settings can only be numbers or text; anything else is a mistake.
             (map (lambda (s)
                    (if (memq (type-of-value s) '(number text)) (value->plain s)
                        (error "a setting must be a number or text, not" s)))
                  ((vector-ref instance 1)))))))
    (vector (car result) (eq? (cdr result) 'stopped)
            (emitted) *wake*
            (if (pair? (cdr result)) (cdr result) '()))))

;; Draw the face. Returns #(error stopped? drawing), with whatever was drawn before any
;; error.
(define (glider-draw file instance)
  (set! *pen* (fresh-pen 0 0))
  (let* ((mine *pen*)
         (result (attempt file (lambda () ((vector-ref instance 7)) #f))))
    (set! *pen* #f)
    (set-pen-outline! mine #f)
    (vector (car result) (eq? (cdr result) 'stopped) (value->plain (finish mine)))))

;; Without this, (random 2) would give the same "random" numbers every time.
(set! *random-state* (random-state-from-platform))

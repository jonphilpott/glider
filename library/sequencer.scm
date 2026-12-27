;; Eight steps of eight notes. Click the squares to switch notes on and off.
(box
  (doc "A step sequencer. Click the squares to switch notes on and off.")
  (in step bang "move along one step")
  (in reset bang "back to the start")
  ;; An event, because every note of a chord matters.
  (out note number event "a MIDI note for each square that is on")

  (setting root 60 "the bottom row, as a MIDI note; 60 is middle C")

  ;; For each step, the rows that are switched on. Only settings are saved with the
  ;; patch, and a setting must be a number or text, so the list is kept as text.
  ;; Handily, Scheme can turn a list into text and back by itself.
  (setting pattern "((0) (2) (4) (7) (4) (2) (0 3) ())" hidden "the rows that are on, for each step")
  (define (steps) (call-with-input-string pattern read))

  (state position -1)

  (define scale #(0 2 4 7 9 12 14 16))   ; pentatonic, so it's hard to sound bad
  (define cell 16)                       ; the size of a square

  (on reset (set! position -1))
  (on step
    (set! position (modulo (+ position 1) 8))
    (for-each (lambda (row) (emit note (+ root (vector-ref scale row))))
              (list-ref (steps) position)))

  (define (toggle rows row)
    (if (memv row rows) (delete row rows) (cons row rows)))

  (on-press (x y)
    (let ((column (clamp (quotient (inexact->exact (floor x)) cell) 0 7))
          (row (clamp (- 7 (quotient (inexact->exact (floor y)) cell)) 0 7)))
      (set! pattern
        (object->string
          (map (lambda (rows i) (if (= i column) (toggle rows row) rows))
               (steps) (iota 8))))))

  (face (* 8 cell) (* 8 cell)
    (for-each
      (lambda (rows column)
        (stroke (if (= column position) ink grey))
        (do ((row 0 (+ row 1))) ((= row 8))
          (if (memv row rows) (fill ink) (no-fill))
          (rect (+ (* column cell) 2) (+ (* (- 7 row) cell) 2) (- cell 4) (- cell 4))))
      (steps) (iota 8))))

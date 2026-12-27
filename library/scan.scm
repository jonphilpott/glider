;; Reads a grid one column at a time and plays it: each live cell is a note, low
;; notes at the bottom. Only every eighth row is listened to on a 64-high grid, so
;; that a crowded grid gives a chord and not a cluster of elbows on a piano.
(box
  (in step bang)
  (in cells grid)                  ; nothing is waiting "on" this, so it's just stored
  (out note number event)
  (setting root 48)
  (setting voices 8)               ; how many rows to listen to
  (state column -1)

  (define scale #(0 2 4 7 9))      ; pentatonic, repeating every octave (12)
  (define (pitch i)
    (+ root (* 12 (quotient i 5)) (vector-ref scale (modulo i 5))))

  (on step
    (when cells
      (set! column (modulo (+ column 1) (grid-width cells)))
      (let ((gap (max 1 (quotient (grid-height cells) (max 1 voices)))))
        (do ((i 0 (+ i 1))) ((= i voices))
          (when (> (grid-ref cells column (- (grid-height cells) 1 (* i gap))) 0)
            (emit note (pitch i))))))))

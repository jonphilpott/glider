;; A slider that sends a number from low to high. Click or drag it.
(box
  (out value number)
  (setting at 0.5 hidden)   ; hidden: saved, but the face shows it instead
  (setting low 0)
  (setting high 1)

  (define (move x)
    (set! at (clamp (/ x 120) 0 1))
    (send))
  (define (send)
    (emit value (+ low (* at (- high low)))))

  (on-start (send))
  (on (at low high) (send))
  (on-press (x y) (move x))
  (on-drag (x y) (move x))

  (face 120 20
    (rect 0 0 120 20)
    (no-stroke)
    (fill ink)
    (rect 0 0 (* at 120) 20)))

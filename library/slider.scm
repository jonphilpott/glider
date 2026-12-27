;; A slider. The number it sends goes from `low` to `high`.
(box
  (doc "A slider. Click or drag it to send a number.")
  (out value number "from low to high")
  ;; hidden: saved with the patch, but the face shows it instead.
  (setting at 0.5 hidden "how far along it is, 0 to 1")
  (setting low 0 "the number at the left end")
  (setting high 1 "the number at the right end")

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

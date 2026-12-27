;; Drawings are values, so a box can take one in, do something to it and pass it on.
(box
  (doc "Repeats a drawing round in a circle, like a kaleidoscope.")
  (in picture drawing "what to repeat")
  (out pattern drawing "all the copies together")
  (setting copies 6 "how many")
  (setting size 300 "the width and height of the result")

  (on (picture copies size)
    (when (drawing? picture)               ; there may not be one yet
      (emit pattern
        (draw size size
          (lambda (w h)
            (translate (/ w 2) (/ h 2))
            (do ((i 0 (+ i 1))) ((>= i copies))
              (push)
              (rotate (* tau (/ i copies)))
              (when (odd? i) (scale 1 -1)) ; every other one is a reflection
              (stamp picture)
              (pop))))))))

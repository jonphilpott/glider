;; An effect: sound comes in, and goes out changed.

(doc "Sweeps a filter up and down, like somebody rocking a wah pedal.")
(in in-left signal "the sound, or its left side")
(in in-right signal "its right side, if there is one")
(in speed signal 0.5 "sweeps per second")
(in mix signal 0.5 "0 is the sound as it was, 1 is all wah")
(out left signal "the left side")
(out right signal "the right side")
(setting low 300 "where the sweep begins, in Hz")
(setting high 2500 "and where it ends")

(sound (left right)
  (let* ((dry (stereo~ in-left in-right))
         (sweep (scale~ (osc~ speed) low high))
         (wet (*~ 4 (filter~ dry sweep 0.6 #:kind 'band))))
    (crossfade~ dry wet mix)))

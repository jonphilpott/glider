;; A bass synth, in the manner of the Roland TB-303. The whole instrument is the (sound ...)
;; at the end. It only describes the sound, so nothing here runs while it's playing.

(doc "A squelchy bass synth. Send it pitches, in Hz.")

;; Signal inputs with a start value get a knob on the box, and can be moved by a wire too.
(in freq signal 110 "each number plays a note at this pitch")
(in cutoff signal 200 "how open the filter is between notes, in Hz")
(in sweep signal 2500 "how much further each note opens it, in Hz")
(in squelch signal 0.8 "the filter's resonance, from 0 to 1")
(out out signal "the sound")

(setting length 0.3 "how long each note lasts, in seconds")
(setting slide 0.04 "how long it takes to glide to the next note, in seconds")
(setting drive 8 "how hard to push it at the end")

(sound out
  (let* ((level (envelope~ freq #:attack 0.003 #:decay length #:sustain 0))
         ;; Multiplied by itself it falls faster, so the filter shuts before the note ends.
         (opening (*~ level level))
         (wave (osc~ (smooth~ freq slide) #:shape 'saw)))
    (*~ 0.7 (clip~ (*~ level (filter~ wave (+~ cutoff (*~ sweep opening)) squelch #:kind 'moog))
                   drive))))

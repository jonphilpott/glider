;; Conway's Game of Life. Change the rule below, save, and watch it carry on.
(box
  (doc "Conway's Game of Life, or any other automaton that counts its neighbours.")
  (in go bang "one generation")
  (in seed grid "replaces all the cells")
  ;; A procedure can travel down a wire. Type one into a listener box and connect it.
  (in rule any "a rule to use instead: (lambda (alive n) ...), giving 1 or 0")
  (out cells grid "the cells, each 0 or 1")

  (setting size 64 "cells along each side")
  (define (soup) (grid-build size size (lambda (x y) (if (< (random 10) 3) 1 0))))
  (state world (soup))

  ;; `n` is how many of the eight neighbours are alive.
  (define (conway alive n)
    (if (or (= n 3) (and (= n 2) (= alive 1))) 1 0))

  (on size (set! world (soup)))
  (on seed (set! world seed))
  (on go
    (let ((old world) (next (if (procedure? rule) rule conway)))
      (set! world (grid-build (grid-width old) (grid-height old)
                    (lambda (x y) (next (grid-ref old x y) (neighbours old x y)))))))

  (on (go seed size) (emit cells world)))

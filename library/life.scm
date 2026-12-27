;; Conway's Game of Life. Change the rule below, save, and watch it carry on.
(box
  (in go bang)              ; one generation per bang
  (in seed grid)            ; replaces all the cells
  (out cells grid)

  (setting size 64)
  (define (soup) (grid-build size size (lambda (x y) (if (< (random 10) 3) 1 0))))
  (state world (soup))

  ;; `n` is how many of the eight neighbours are alive.
  (define (rule alive n)
    (if (or (= n 3) (and (= n 2) (= alive 1))) 1 0))

  (on size (set! world (soup)))
  (on seed (set! world seed))
  (on go
    (let ((old world))
      (set! world (grid-build (grid-width old) (grid-height old)
                    (lambda (x y) (rule (grid-ref old x y) (neighbours old x y)))))))

  (on-input (emit cells world)))

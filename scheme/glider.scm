;;; glider.scm - the Scheme half of Scheme boxes.
;;;
;;; This file has two audiences:
;;;   1. People writing boxes, who use `box`, `emit`, `wake-in`, `rect` and so on.
;;;      The README lists them all.
;;;   2. src/script.cpp, which calls the `glider-...` procedures at the bottom.
;;;
;;; HOW THE TWO HALVES TALK. While a box is running, Scheme never calls into C++.
;;; It just makes a note of what the box wants ("emit this", "wake me then") and
;;; hands the whole list back when it has finished. That matters because a Scheme
;;; error abandons whatever was running by jumping straight out of it. Jumping
;;; over C++ code would skip its destructors, leaking memory or worse. If there is
;;; never any C++ in the middle, there is nothing to skip.

(define-module (glider)
  #:use-module (rnrs bytevectors)
  #:use-module (srfi srfi-1)
  #:use-module (srfi srfi-9)
  #:use-module (ice-9 match)
  #:use-module (system base compile)
  #:use-module (system vm frame)
  #:use-module (system vm program)
  #:use-module ((system vm vm) #:select (call-with-stack-overflow-handler))
  #:export (box
            emit now wake-in wake-at bang
            make-grid grid? grid-width grid-height grid-cells
            grid-ref grid-set! grid-build neighbours
            line rect circle text draw-grid
            fill no-fill stroke no-stroke ink grey paper
            clamp
            ;; helpers that `box` expands into; not for direct use
            make-definition make-output set-face-size!
            ;; for C++
            glider-read glider-write glider-load glider-new glider-carry
            glider-run glider-draw))

;;; ------------------------------------------------------------------ grids ---
;;; A grid is a width, a height, and one long row of bytes (0 to 255).

(define-record-type grid
  (%make-grid width height cells)
  grid?
  (width grid-width)
  (height grid-height)
  (cells grid-cells))

(define* (make-grid width height #:optional (value 0))
  (%make-grid width height (make-bytevector (* width height) value)))

;; `define-inlinable` pastes the body in wherever it's used, which saves a
;; procedure call per cell. Worth it for something called a million times.
;;
;; `modulo` makes the edges wrap round, so the cell to the left of column 0 is the
;; last column. That's what most automata want.
(define-inlinable (grid-ref g x y)
  (let ((w (grid-width g)))
    (bytevector-u8-ref (grid-cells g)
                       (+ (* w (modulo y (grid-height g))) (modulo x w)))))

(define-inlinable (grid-set! g x y value)
  (let ((w (grid-width g)))
    (bytevector-u8-set! (grid-cells g)
                        (+ (* w (modulo y (grid-height g))) (modulo x w))
                        value)))

;; Make a new grid by asking (f x y) what goes in each cell.
(define-inlinable (grid-build width height f)
  (let ((cells (make-bytevector (* width height) 0)))
    (let row ((y 0))
      (when (< y height)
        (let column ((x 0))
          (when (< x width)
            (bytevector-u8-set! cells (+ (* y width) x) (f x y))
            (column (+ x 1))))
        (row (+ y 1))))
    (%make-grid width height cells)))

;; The sum of the eight cells around (x, y), wrapping at the edges. Working out
;; the wrapped rows and columns once each is much quicker than eight grid-refs.
(define (neighbours g x y)
  (let* ((w (grid-width g)) (h (grid-height g)) (cells (grid-cells g))
         (left (if (= x 0) (- w 1) (- x 1)))
         (right (if (= x (- w 1)) 0 (+ x 1)))
         (above (* w (if (= y 0) (- h 1) (- y 1))))
         (here (* w y))
         (below (* w (if (= y (- h 1)) 0 (+ y 1)))))
    (define-syntax-rule (cell row column) (bytevector-u8-ref cells (+ row column)))
    (+ (cell above left) (cell above x) (cell above right)
       (cell here left) (cell here right)
       (cell below left) (cell below x) (cell below right))))

(define (clamp value low high) (max low (min high value)))

;;; ----------------------------------------------- what a running box can do ---

(define bang 'bang)

(define *now* 0)
(define *emits* '())       ; newest first
(define *wake* #f)

;; The time this is meant to be happening, in seconds.
(define (now) *now*)
(define (wake-at time) (set! *wake* (exact->inexact time)))
(define (wake-in seconds) (wake-at (+ *now* seconds)))

;; What an output's name stands for inside a box.
(define-record-type output
  (make-output index name type)
  output?
  (index output-index)
  (name output-name)
  (type output-type))

;; Send a value. (emit out) on its own sends a bang.
(define* (emit out #:optional (value bang))
  (unless (output? out)
    (error "emit: the first thing must be an output of this box, not" out))
  (let ((type (output-type out)))
    (unless (or (memq type '(any bang)) (eq? type (type-of-value value)))
      (error (format #f "output \"~a\" sends a ~a, but was given" (output-name out) type) value))
    (set! *emits* (cons (cons (output-index out)
                              (if (eq? type 'bang) bang (value->plain value)))
                        *emits*))))

(define (type-of-value v)
  (cond ((real? v) 'number)
        ((string? v) 'text)
        ((grid? v) 'grid)
        ((or (list? v) (vector? v)) 'list)
        ((eq? v bang) 'bang)
        (else #f)))

;; C++ only understands a few plain shapes, so translate on the way in and out.
;; A grid travels as #(width height bytes).
(define (value->plain v)
  (cond ((real? v) (exact->inexact v))
        ((or (string? v) (eq? v bang)) v)
        ((grid? v) (vector (grid-width v) (grid-height v) (grid-cells v)))
        ((list? v) (map value->plain v))
        ((vector? v) (map value->plain (vector->list v)))
        (else (error "this can't travel down a wire:" v))))

(define (plain->value p)
  (cond ((vector? p) (%make-grid (vector-ref p 0) (vector-ref p 1) (vector-ref p 2)))
        ((pair? p) (map plain->value p))
        ;; Whole numbers become exact ones, so they can be used to count and to
        ;; index. Scheme insists on that: (vector-ref v 2.0) is an error.
        ((and (real? p) (inexact? p) (integer? p) (< (abs p) 9e15)) (inexact->exact p))
        (else p)))

;;; ---------------------------------------------------------------- drawing ---
;;; Drawing commands are recorded, not painted. C++ paints the recording every
;;; frame, and only asks for a new one when the box has done something.
;;; This is the seed of the bigger drawing API planned in the README.

(define ink 1)
(define grey 2)
(define paper 3)

(define *shapes* '())
(define *fill* 0)          ; 0 means "none"
(define *stroke* ink)
(define *face-width* 0)
(define *face-height* 0)

(define (fill colour) (set! *fill* colour))
(define (no-fill) (set! *fill* 0))
(define (stroke colour) (set! *stroke* colour))
(define (no-stroke) (set! *stroke* 0))

(define (set-face-size! width height)
  (set! *face-width* (exact->inexact width))
  (set! *face-height* (exact->inexact height)))

(define (record! kind a b c d extra)
  (set! *shapes* (cons (vector kind (exact->inexact a) (exact->inexact b)
                               (exact->inexact c) (exact->inexact d)
                               *fill* *stroke* extra)
                       *shapes*)))

(define (line x1 y1 x2 y2) (record! 0 x1 y1 x2 y2 #f))
(define (rect x y width height) (record! 1 x y width height #f))
(define (circle x y radius) (record! 2 x y radius 0 #f))
(define (text string x y)
  (record! 3 x y 0 0 (if (string? string) string (object->string string display))))
(define (draw-grid g x y width height) (record! 4 x y width height (value->plain g)))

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

(define-record-type definition
  (make-definition inputs outputs settings face? mouse? maker)
  definition?
  (inputs definition-inputs)       ; ((name type triggers?) ...)
  (outputs definition-outputs)     ; ((name type flow) ...)
  (settings definition-settings)   ; ((name default shown?) ...)
  (face? definition-face?)
  (mouse? definition-mouse?)
  (maker definition-maker))

(define %types '(any bang number text list grid))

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
        (complain "the type must be any, bang, number, text, list or grid" clause)))
    ;; Give each item its position: (a b) -> ((0 . a) (1 . b))
    (define (number-from start syntaxes) (map cons (iota (length syntaxes) start) syntaxes))
    (define (name-string id) (symbol->string (syntax->datum id)))

    (syntax-case whole ()
      ((_ clause ...)
       (let* ((clauses #'(clause ...))
              (all-of (lambda (word) (filter (lambda (c) (eq? (head c) word)) clauses)))
              ;; Every body given for e.g. on-wake, joined end to end.
              (bodies (lambda (word) (append-map (lambda (c) (cdr (items c))) (all-of word))))

              ;; 1. Reject anything we don't recognise, with a helpful message.
              (checked (for-each
                  (lambda (c)
                    (unless (memq (head c) '(in out setting state on on-input on-start on-wake
                                             on-press on-drag on-release face
                                             define define* define-syntax define-syntax-rule
                                             define-values define-inlinable define-record-type))
                      (complain "expected (in ...), (out ...), (setting ...), (state ...), (on ...), (on-input ...), (on-start ...), (on-wake ...), (on-press ...), (on-drag ...), (on-release ...), (face ...) or (define ...)" c)))
                  clauses))

              ;; 2. Ports and settings, each taken apart into (name type extra).
              (ins (map (lambda (c)
                          (syntax-case c ()
                            ((_ name type) (identifier? #'name) (begin (check-type #'type c) (list #'name #'type #'#f)))
                            ((_ name type start) (identifier? #'name) (begin (check-type #'type c) (list #'name #'type #'start)))
                            (_ (complain "should look like (in name type) or (in name type start-value)" c))))
                        (all-of 'in)))
              (outs (map (lambda (c)
                           (syntax-case c ()
                             ((_ name type) (identifier? #'name) (begin (check-type #'type c) (list #'name #'type #'auto)))
                             ((_ name type flow)
                              (and (identifier? #'name) (memq (syntax->datum #'flow) '(event value)))
                              (begin (check-type #'type c) (list #'name #'type #'flow)))
                             (_ (complain "should look like (out name type), optionally with event or value on the end" c))))
                         (all-of 'out)))
              (settings (map (lambda (c)
                               (syntax-case c ()
                                 ((_ name start) (identifier? #'name) (list #'name #'start #'#t))
                                 ((_ name start word) (and (identifier? #'name) (eq? (syntax->datum #'word) 'hidden))
                                  (list #'name #'start #'#f))
                                 (_ (complain "should look like (setting name start-value), optionally with hidden on the end" c))))
                             (all-of 'setting)))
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
              (on-input (bodies 'on-input))
              ;; An input runs the box if something is listening for it.
              (triggers? (lambda (index)
                           (or (pair? on-input) (any (lambda (o) (memv index (car o))) ons))))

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

         (when (> (length (all-of 'face)) 1) (complain "only one (face ...) is allowed" whole))

         ;; 6. Put it all together. #` starts a template, #, drops a value into it,
         ;;    and #,@ drops in a whole list of them.
         (with-syntax
             ((((in-name in-type in-start) ...) ins)
              ((in-info ...) (map (lambda (n i) #`(#,(name-string (car i)) #,(cadr i) #,(if (triggers? n) #'#t #'#f)))
                                  (iota input-count) ins))
              ((out-info ...) (map (lambda (o) #`(#,(name-string (car o)) #,(cadr o) #,(caddr o))) outs))
              (((set-name set-start set-shown) ...) settings)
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
           #'(make-definition
              '(in-info ...)
              '(out-info ...)
              (list (list set-string set-start set-shown) ...)
              has-face has-mouse
              (lambda (saved-settings)
                (define in-name in-start) ...
                (define set-name (list-ref saved-settings set-position)) ...
                out-define ...
                inner ...
                (vector
                 ;; 0: store a value in an input or setting
                 (lambda (index value)
                   (case index ((watched-index) (set! watched-name value)) ... (else #f)))
                 ;; 1: what are the settings now?
                 (lambda () (list set-name ...))
                 ;; 2: how to read and replace each state, by name
                 (list (list 'state-name (lambda () state-name) (lambda (v) (set! state-name v))) ...)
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
                 (lambda () (let () face ... #t)))))))))))

;;; ---------------------------------------------------------- called from C++ ---
;;; None of these may ever let an error escape, so each reports it as a value.

(define *file* "")   ; the box file being run, for finding line numbers

;; Which line of the box's own file went wrong? Look back through the calls in
;; progress for the first one that came from it. Only the nearest 60 are searched,
;; as runaway recursion can leave a million.
(define (line-in-progress)
  (let* ((stack (make-stack #t)) (depth (min 60 (stack-length stack))))
    (let loop ((i 0))
      (and (< i depth)
           (let ((source (frame-source (stack-ref stack i))))
             (if (and source (equal? (source:file source) *file*))
                 (+ 1 (source:line source))
                 (loop (+ i 1))))))))

(define (explain key args line)
  (let ((message
         (case key
           ((glider-stop) "took too long, so it was stopped")
           ((glider-deep) "called itself too many times")
           (else (string-trim-both
                  (call-with-output-string (lambda (port) (print-exception port #f key args))))))))
    ;; Errors found while reading or compiling already say where they are.
    (if line (format #f "line ~a: ~a" line message) message)))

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

;; Read a patch file: data only, never run. #f if the brackets are wrong.
(define (glider-read string)
  (catch #t (lambda () (call-with-input-string string read)) (lambda _ #f)))
(define (glider-write data) (object->string data))

;; Compile a box file. Each file gets a module (a private set of names) of its own,
;; so two files can both have a helper called "step".
(define (glider-load file source)
  (attempt file
    (lambda ()
      (let ((module (make-fresh-user-module)) (port (open-input-string source)))
        (for-each (lambda (name) (module-use! module (resolve-interface name)))
                  '((rnrs bytevectors) (srfi srfi-1) (ice-9 match) (glider)))
        (set-port-filename! port file)
        (let loop ((found #f))
          (let ((form (read-syntax port)))
            (if (eof-object? form)
                (let ((d (or found (error "there is no (box ...) in this file"))))
                  (vector d (definition-inputs d) (definition-outputs d)
                          (map (lambda (s) (list (car s) (value->plain (cadr s)) (caddr s)))
                               (definition-settings d))
                          (definition-face? d) (definition-mouse? d)))
                (let ((value (compile form #:env module #:warning-level 0)))
                  (loop (if (definition? value) value found))))))))))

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

;; Run one handler. `news` is ((index . value) ...) to store first; `arrived` lists
;; the indexes that should trigger something.
;; Returns #(error stopped? emits wake-time settings).
(define (glider-run file instance operation news arrived time x y)
  (set! *now* time)
  (set! *emits* '())
  (set! *wake* #f)
  (let ((result
         (attempt file
           (lambda ()
             (for-each (lambda (n) ((vector-ref instance 0) (car n) (plain->value (cdr n)))) news)
             (case operation
               ((0) ((vector-ref instance 3) arrived))
               ((1) ((vector-ref instance 4)))
               ((2) ((vector-ref instance 5)))
               ((3 4 5) ((vector-ref instance 6) (- operation 3) x y)))
             ;; Settings can only be numbers or text; anything else is a mistake.
             (map (lambda (s)
                    (if (memq (type-of-value s) '(number text)) (value->plain s)
                        (error "a setting must be a number or text, not" s)))
                  ((vector-ref instance 1)))))))
    (vector (car result) (eq? (cdr result) 'stopped)
            (reverse *emits*) *wake*
            (if (pair? (cdr result)) (cdr result) '()))))

;; Draw the face. Returns #(error stopped? width height shapes).
(define (glider-draw file instance)
  (set! *shapes* '())
  (no-fill)
  (stroke ink)
  (set-face-size! 0 0)
  (let ((result (attempt file (lambda () ((vector-ref instance 7)) #f))))
    (vector (car result) (eq? (cdr result) 'stopped) *face-width* *face-height* (reverse *shapes*))))

;; Without this, (random 2) would give the same "random" numbers every time.
(set! *random-state* (random-state-from-platform))

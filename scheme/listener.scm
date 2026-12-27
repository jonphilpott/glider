;;; listener.scm - typing Scheme while a patch runs.
;;;
;;; There are two places to type, and both work the same way underneath:
;;;   - a NOTEBOOK box, a page of cells with an input and an output;
;;;   - the listener PANEL (Ctrl+L), which can also see and change the whole patch.
;;;
;;; The same rule applies here as in glider.scm: while your code runs, Scheme never
;;; calls into C++. The panel is handed a description of the patch before each line,
;;; and `connect`, `set` and friends only make a list of changes, which C++ carries
;;; out once the line has finished. A pleasant side effect is that a line works
;;; completely or not at all: if any of it goes wrong, nothing has been touched.

(define-module (glider listener)
  #:use-module (glider)
  #:use-module (rnrs bytevectors)
  #:use-module (srfi srfi-1)
  #:use-module (srfi srfi-9)
  #:use-module (srfi srfi-9 gnu)
  #:use-module (ice-9 match)
  #:use-module (ice-9 pretty-print)
  #:use-module (ice-9 documentation)
  #:use-module (ice-9 regex)
  #:use-module (ice-9 session)
  #:use-module (ice-9 textual-ports)
  #:use-module (system base compile)
  #:use-module ((system vm loader) #:select (load-thunk-from-memory))
  #:use-module (system vm program)
  #:export (glider-setup glider-session glider-eval glider-prepare glider-definition? glider-affected glider-mentions-in?
            glider-show glider-inspect glider-about glider-undocumented))

;;; ------------------------------------------------------------------ pages ---
;;; What (describe ...) and friends give back: text to be shown as it is, without
;;; quotes round it.

(define-record-type page (make-page text) page? (text page-text))

(define (lines->page lines) (make-page (string-join lines "\n")))

;;; ------------------------------------------------------- the kinds of box ---
;;; A `card` says what a kind of box does. C++ supplies the cards for its own boxes.
;;; For boxes written in Scheme we read the file, without running it: the
;;; description is right there in the (box ...) form.

(define-record-type card
  (make-card name about inputs outputs settings file)
  card?
  (name card-name)
  (about card-about)
  (inputs card-inputs)         ; ((name type about) ...)
  (outputs card-outputs)       ; ((name type about) ...)
  (settings card-settings)     ; ((name default about) ...)
  (file card-file))            ; the .scm file, or #f

(define *native-cards* '())
(define *library* "library")

;; Called by C++ at the start. Each native box is (name about inputs outputs settings).
(define (glider-setup folder natives)
  (set! *library* folder)
  (set! *native-cards* (map (lambda (n) (apply make-card (append n '(#f)))) natives)))

(define (read-forms string)
  (call-with-input-string string
    (lambda (port)
      (let loop ((forms '()))
        (let ((form (read port)))
          (if (eof-object? form) (reverse forms) (loop (cons form forms))))))))

(define (file->string file) (call-with-input-file file get-string-all #:encoding "UTF-8"))

(define (script-file name)
  (let ((file (string-append *library* "/" name ".scm")))
    (and (not (string-index name #\/)) (file-exists? file) file)))

;; These follow the same rules as the `box` macro in glider.scm.
(define (file->card name file)
  (let* ((box (or (find (lambda (f) (and (pair? f) (eq? (car f) 'box))) (read-forms (file->string file))) '(box)))
         (clauses (filter pair? (cdr box)))
         (all-of (lambda (word) (filter (lambda (c) (and (eq? (car c) word) (list? c))) clauses)))
         ;; The description is the last string, if there's one where it's allowed.
         (about-after (lambda (n c) (let ((extra (drop c (min n (length c))))) (if (and (pair? extra) (string? (last extra))) (last extra) "")))))
    (make-card name
               (match (all-of 'doc) (((_ (? string? words)) . _) words) (_ ""))
               (map (match-lambda
                      ((and c (_ name type . _))
                       (list (symbol->string name) (symbol->string type) (about-after (if (eq? type 'text) 4 3) c))))
                    (all-of 'in))
               (map (match-lambda
                      ((and c (_ name type . _)) (list (symbol->string name) (symbol->string type) (about-after 3 c))))
                    (all-of 'out))
               (map (match-lambda
                      ((and c (_ name start . _)) (list (symbol->string name) start (about-after 3 c))))
                    (all-of 'setting))
               file)))

(define (find-card name)
  (or (find (lambda (c) (string=? (card-name c) name)) *native-cards*)
      (let ((file (script-file name)))
        (and file (file->card name file)))))

(define (all-cards)
  (append *native-cards*
          (filter-map (lambda (f)
                        (let ((name (string-drop-right f 4)))
                          ;; A file with a mistake in it shouldn't spoil the search.
                          (and (not (find (lambda (c) (string=? (card-name c) name)) *native-cards*))
                               (false-if-exception (file->card name (script-file name))))))
                      (or (scandir* *library*) '()))))
(define (scandir* folder)
  (and (file-exists? folder)
       (let ((directory (opendir folder)))
         (let loop ((names '()))
           (let ((name (readdir directory)))
             (cond ((eof-object? name) (closedir directory) (sort names string<?))
                   ((and (string-suffix? ".scm" name) (> (string-length name) 4)) (loop (cons name names)))
                   (else (loop names))))))))

;; One line about a box, for the "add box" menu.
(define (glider-about name)
  (or (false-if-exception (let ((card (find-card name))) (and card (card-about card)))) ""))

;;; ---------------------------------------------------- the patch, as we see it ---
;;; Before each line in the panel, C++ describes the open patch as
;;;   (boxes wires)
;;; where a box is #(name type about inputs outputs settings inside),
;;;       a port is (name type about value), with the value left off if there is none,
;;;       a setting is (name value about),
;;;       `inside` is another (boxes wires), for a patch box, or #f,
;;;       a wire is (from-box output to-box input).

(define *world* #f)
(define *changes* '())       ; newest first
(define *new-names* '())     ; given to boxes by this very line

(define (box-name b) (vector-ref b 0))
(define (box-type b) (vector-ref b 1))
(define (box-about b) (vector-ref b 2))
(define (box-inputs b) (vector-ref b 3))
(define (box-outputs b) (vector-ref b 4))
(define (box-settings b) (vector-ref b 5))
(define (box-inside b) (vector-ref b 6))

(define (need-panel)
  (unless *world* (error "only the listener panel (Ctrl+L) can see the patch")))

;; Names may be written 'life-1 or "life-1".
(define (->name x)
  (cond ((symbol? x) (symbol->string x))
        ((string? x) x)
        (else (error "expected a name, like 'life-1, but got" x))))

;; 'patch-1/life-2 means the box life-2 inside patch-1.
(define (find-box name)
  (let loop ((world *world*) (parts (string-split name #\/)))
    (let ((b (and world (find (lambda (b) (string=? (box-name b) (car parts))) (car world)))))
      (cond ((not b) #f)
            ((null? (cdr parts)) b)
            (else (loop (box-inside b) (cdr parts)))))))

(define (box-called x)
  (or (find-box (->name x))
      (error (format #f "there is no box called ~a. Try (boxes)" (->name x)))))

(define (change! . what) (need-panel) (set! *changes* (cons what *changes*)))

;;; ----------------------------------------------- commands for the panel ---

(document! 'boxes
  "(boxes) or (boxes 'patch-1)"
  "The names of the boxes in the patch on show, or inside a patch box. Panel only.")
(define* (boxes #:optional inside)
  (need-panel)
  (map (lambda (b) (string->symbol (box-name b)))
       (car (if inside
                (or (box-inside (box-called inside)) (error "that isn't a patch:" inside))
                *world*))))

(document! 'wires
  "(wires)"
  "Every wire in the patch on show, as (from-box output to-box input). Panel only.")
(define (wires)
  (need-panel)
  (map (lambda (w) (map string->symbol w)) (cadr *world*)))

(document! 'value
  "(value 'box ['port])"
  "The latest value at a box's output, input or setting. Without a name, its first output. #f if nothing has been there yet. Panel only.")
(define* (value box #:optional port)
  (need-panel)
  (let* ((b (box-called box))
         (ports (append (box-outputs b) (box-inputs b)))
         (p (if port (assoc (->name port) ports) (and (pair? ports) (car ports))))
         (setting (and port (not p) (assoc (->name port) (box-settings b)))))
    (cond (p (and (pair? (cdddr p)) (plain->value (cadddr p))))
          (setting (plain->value (cadr setting)))
          (else (error (format #f "~a has nothing called ~a. Try (describe '~a)" (->name box) port (->name box)))))))

(document! 'set
  "(set 'box 'setting value)"
  "Change a setting, just as if you had typed it on the box. Panel only.")
(define (set box setting value)
  (unless (or (real? value) (string? value)) (error "a setting must be a number or text, not" value))
  (change! "set" (->name box) (->name setting) (value->plain value)))

(document! 'send
  "(send 'box) or (send 'box 'input [value])"
  "Send a value to a box's input as if down a wire: the first input if you don't say which, and a bang if you don't give a value. Panel only.")
(define* (send box #:optional (input "") (value bang))
  (change! "send" (->name box) (->name input) (value->plain value)))

(define (ends word args)
  (match args
    ((from to) (change! word (->name from) "" (->name to) ""))
    ((from to input) (change! word (->name from) "" (->name to) (->name input)))
    ((from output to input) (change! word (->name from) (->name output) (->name to) (->name input)))
    (_ (error (format #f "should look like (~a 'from 'to), (~a 'from 'to 'input) or (~a 'from 'output 'to 'input)" word word word)))))

(document! 'connect
  "(connect 'from 'to), (connect 'from 'to 'input) or (connect 'from 'output 'to 'input)"
  "Join two boxes with a wire. Ports you don't name are the first ones. Panel only.")
(define (connect . args) (ends "connect" args))

(document! 'disconnect
  "(disconnect 'from 'to), and as for connect"
  "Remove a wire. Panel only.")
(define (disconnect . args) (ends "disconnect" args))

(document! 'add-box
  "(add-box 'type [x y])"
  "Add a box and return its name, so you can write (connect (add-box 'clock) 'life-1). Works for saved patches too. Panel only.")
(define* (add-box type #:optional x y)
  (need-panel)
  (let* ((base (string-map (lambda (c) (if (or (char-alphabetic? c) (char-numeric? c) (memv c '(#\- #\_))) c #\-)) (->name type)))
         (taken (append *new-names* (map box-name (car *world*))))
         (name (let loop ((n 1))
                 (let ((name (format #f "~a-~a" base n)))
                   (if (member name taken) (loop (+ n 1)) name)))))
    (set! *new-names* (cons name *new-names*))
    (change! "add" (->name type) name (and x (exact->inexact x)) (and y (exact->inexact y)))
    (string->symbol name)))

(document! 'remove-box "(remove-box 'box)" "Delete a box and its wires. Panel only.")
(define (remove-box box) (change! "remove" (->name box)))

(document! 'rename
  "(rename 'box 'new-name)"
  "Give a box a name of your own. Its wires stay put. Panel only.")
(define (rename box new) (set! *new-names* (cons (->name new) *new-names*)) (change! "rename" (->name box) (->name new)))

(document! 'move "(move 'box x y)" "Put a box somewhere else on the canvas. Panel only.")
(define (move box x y) (change! "move" (->name box) (exact->inexact x) (exact->inexact y)))

;;; ----------------------------------------------------- explaining things ---

;; Print any value on one line, cut short if it's long.
(define* (short value #:optional (width 60))
  ;; Guile prints a procedure with no name as #<procedure 5fd391 at entry:1:0 (alive n)>.
  ;; Leave out its address in memory and so on, which nobody wants to know.
  (regexp-substitute/global #f "#<procedure [0-9a-f]+ at .*:[0-9]+:[0-9]+ \\("
    (string-trim-both (call-with-output-string (lambda (port) (truncated-print value port #:width width))))
    'pre "#<procedure (" 'post))

(define (pad string width) (string-append string (make-string (max 1 (- width (string-length string))) #\space)))

;; Three neat columns: ((name type about) ...).
(define (columns rows)
  (let ((width (lambda (get) (+ 2 (fold max 0 (map (lambda (r) (string-length (get r))) rows))))))
    (map (lambda (r)
           (string-trim-right (string-append "  " (pad (car r) (width car)) (pad (cadr r) (width cadr)) (caddr r))))
         rows)))
(define (section title rows) (if (null? rows) '() (cons title (columns rows))))

(define (describe-card c)
  (lines->page
    `(,(if (string-null? (card-about c)) (card-name c) (string-append (card-name c) ": " (card-about c)))
      ,@(section "inputs" (card-inputs c))
      ,@(section "outputs" (card-outputs c))
      ,@(section "settings" (map (lambda (s) (list (car s) (short (cadr s) 30) (caddr s))) (card-settings c)))
      ,@(if (card-file c) (list (format #f "from ~a" (card-file c))) '()))))

(define (describe-box b)
  (define (port p)
    (list (car p) (cadr p)
          (string-append (caddr p)
                         (if (pair? (cdddr p)) (format #f "~anow ~a" (if (string-null? (caddr p)) "" "; ") (short (plain->value (cadddr p)) 40)) ""))))
  (lines->page
    `(,(format #f "~a, a ~a box~a" (box-name b) (box-type b)
               (if (string-null? (box-about b)) "" (string-append ": " (box-about b))))
      ,@(section "inputs" (map port (box-inputs b)))
      ,@(section "outputs" (map port (box-outputs b)))
      ,@(section "settings" (map (lambda (s) (list (car s) (short (plain->value (cadr s)) 40) (caddr s))) (box-settings b)))
      ,@(if (box-inside b) (list (format #f "contains ~a boxes" (length (car (box-inside b))))) '()))))

(define (describe-name name)
  (let ((symbol (string->symbol name)))
    (cond
      ((and *world* (find-box name)) => describe-box)
      ((find-card name) => describe-card)
      ((documentation symbol)
       => (lambda (d) (lines->page (list (car d) (cdr d)))))
      ;; Something of the user's own, or one of Guile's.
      ((module-variable (current-module) symbol)
       => (lambda (variable)
            (let* ((v (and (variable-bound? variable) (variable-ref variable)))
                   (words (or (and (procedure? v) (procedure-documentation v))
                              (search-documentation-files symbol))))
              (lines->page
                (append (list (format #f "~a: ~a" name (if (macro? v) "a macro" (short v))))
                        (if (string? words) (list (string-trim-both words)) '()))))))
      ((search-documentation-files symbol) => (lambda (words) (make-page (string-trim-both words))))
      (else (error (format #f "nothing is called ~a. Try (apropos \"~a\")" name name))))))

(document! 'describe
  "(describe 'thing)"
  "Explains anything: a box on the canvas ('life-1), a kind of box ('life), or something you can call ('emit). Given a value instead, says what it is.")
(define (describe thing)
  (cond ((or (symbol? thing) (string? thing)) (describe-name (->name thing)))
        ((and (procedure? thing) (procedure-name thing) (documentation (procedure-name thing)))
         (describe-name (symbol->string (procedure-name thing))))
        (else
         (lines->page
           (cons (short thing)
                 (let ((words (and (procedure? thing) (procedure-documentation thing)))) (if words (list words) '())))))))

(document! 'apropos
  "(apropos \"word\")"
  "Everything with that word in its name or description: boxes on the canvas, kinds of box, and things you can call.")
(define (apropos word)
  (let* ((word (string-downcase (->name word)))
         (match? (lambda strings (any (lambda (s) (string-contains (string-downcase s) word)) strings)))
         (first-sentence (lambda (s) (let ((dot (string-contains s ". "))) (if dot (substring s 0 (+ dot 1)) s))))
         (here (if *world*
                   (filter-map (lambda (b) (and (match? (box-name b) (box-type b))
                                                (list (box-name b) "" (format #f "a ~a box" (box-type b)))))
                               (car *world*))
                   '()))
         (kinds (filter-map (lambda (c)
                              (and (apply match? (card-name c) (card-about c)
                                          (append-map (lambda (p) (list (car p) (caddr p)))
                                                      (append (card-inputs c) (card-outputs c) (card-settings c))))
                                   (list (card-name c) "" (card-about c))))
                            (all-cards)))
         (ours (filter-map (lambda (name)
                             (let ((d (documentation name)))
                               (and (match? (symbol->string name) (cdr d))
                                    (list (symbol->string name) "" (first-sentence (cdr d))))))
                           (documented-names)))
         ;; Guile has thousands, so only names are searched, and only some are shown.
         (guile (sort (filter (lambda (s) (not (documentation s))) (apropos-internal (regexp-quote word)))
                      (lambda (a b) (string<? (symbol->string a) (symbol->string b)))))
         (lines (append (section "on the canvas" here) (section "kinds of box" kinds) (section "things to call" ours)
                        (if (null? guile) '()
                            (list "in Guile"
                                  (string-append "  " (string-join (map symbol->string (take guile (min 30 (length guile)))) " ")
                                                 (if (> (length guile) 30) " ..." "")))))))
    (if (null? lines) (make-page (format #f "nothing mentions \"~a\"" word)) (lines->page lines))))

(document! 'source
  "(source 'life)"
  "The Scheme file behind a box. Takes a kind of box, or in the panel, a box on the canvas.")
(define (source thing)
  (let* ((name (->name thing))
         (b (and *world* (find-box name)))
         (kind (if b (box-type b) name))
         (file (and (not (find (lambda (c) (string=? (card-name c) kind)) *native-cards*)) (script-file kind))))
    (cond (file (make-page (string-trim-right (file->string file))))
          ((find-card kind) (error (format #f "~a is written in C++; see src/boxes.cpp" kind)))
          (else (error (format #f "there is no kind of box called ~a" kind))))))

(document! 'help "(help)" "Where to start.")
(define (help)
  (lines->page
    (append
      '("In a notebook, Shift+Enter runs a cell. In the panel, Enter runs the line; the up arrow brings back earlier ones."
        "(describe 'life) explains something, (apropos \"grid\") searches, (source 'life) shows the code."
        "In a notebook, `in` is the latest input. A cell's result goes to the output, or use (emit out value)."
        "(define speed (slider 1 20)) makes a slider. Live cells that use speed run again when it moves."
        "The panel (Ctrl+L) can also see and change the patch: try (boxes)."
        ""
        "Things to call:")
      (columns (map (lambda (n) (list (symbol->string n) "" (car (documentation n)))) (documented-names))))))

(document! 'in "in" "In a notebook: the latest value to arrive, or #f if nothing has.")
(document! 'out "out" "In a notebook: its output, for (emit out value).")

;;; --------------------------------------------------------------- controls ---
;;; A cell can contain controls: (define speed (slider 1 20)). The trick is that
;;; `slider` simply RETURNS A NUMBER. The first time, that's its starting value. C++
;;; draws a slider under the cell, and when you move it, runs the whole cell again with
;;; the new position waiting in *positions*, so this time `slider` returns that. So
;;; there's nothing special about `speed`: it is an ordinary variable, defined again.
;;;
;;; Controls are matched to their positions by order: the first one called gets the
;;; first position, and so on.

(define *positions* #f)      ; still to be handed out, or #f where controls can't be used
(define *controls* '())      ; what to draw, newest first

(define (control! . what)
  (unless *positions* (error (format #f "~a only works in a notebook" (car what))))
  (when (> (length *controls*) 50) (error "that's too many controls for one cell"))
  (set! *controls* (cons (cons* (car what) *label* (cdr what)) *controls*)))
;; What the control should be called, if it's in a definition: (define speed (slider 1 20)).
(define *label* "")
(define (label-for form)
  (match form (('define (? symbol? name) _) (symbol->string name)) (_ "")))
(define (position start)
  (if (pair? *positions*)
      (let ((p (car *positions*))) (set! *positions* (cdr *positions*)) p)
      start))

(document! 'slider
  "(slider low high [start [step]])"
  "In a notebook: a slider under the cell, giving a number. Use it as (define speed (slider 1 20)). It moves in whole numbers if low and high are whole and at least 10 apart, or in steps if you say.")
(define* (slider low high #:optional (start low) step)
  (let* ((exact? (lambda (n) (and (exact? n) (integer? n))))
         (step (or step (and (exact? low) (exact? high) (>= (- high low) 10) 1)))
         (p (clamp (position start) low high))
         (p (if step (clamp (+ low (* step (inexact->exact (round (/ (- p low) step))))) low high) p)))
    (control! "slider" (exact->inexact p) (exact->inexact low) (exact->inexact high) (exact->inexact (or step 0)))
    p))

(document! 'toggle "(toggle [on])" "In a notebook: a tick box under the cell, giving #t or #f.")
(define* (toggle #:optional on)
  (let ((on (not (zero? (position (if on 1 0))))))
    (control! "toggle" (if on 1.0 0.0))
    on))

(document! 'choice
  "(choice list [start])"
  "In a notebook: a menu under the cell, giving one of the things in the list. The start is a position, counting from 0.")
(define* (choice options #:optional (start 0))
  (let ((n (clamp (inexact->exact (round (position start))) 0 (- (length options) 1))))
    (apply control! "choice" (exact->inexact n) (map (lambda (o) (if (string? o) o (short o 30))) options))
    (list-ref options n)))

(document! 'show
  "(show 'life-1)"
  "In a notebook: puts the working face of another box on the page. It must be in the same patch.")
(define (show box) (control! "show" (->name box)))

;;; --------------------------------------------------------------- sessions ---
;;; Each notebook has a module of its own: a private set of names. So two notebooks
;;; can both define `rule` without treading on each other.

(define %commands
  `((boxes . ,boxes) (wires . ,wires) (value . ,value) (set . ,set) (send . ,send) (connect . ,connect)
    (disconnect . ,disconnect) (add-box . ,add-box) (remove-box . ,remove-box) (rename . ,rename) (move . ,move)
    (describe . ,describe) (apropos . ,apropos) (source . ,source) (help . ,help)
    (slider . ,slider) (toggle . ,toggle) (choice . ,choice) (show . ,show)))

(define (not-here name)
  (lambda _ (error (format #f "~a only works inside a (box ...)" name))))

(define (glider-session)
  (let ((module (make-fresh-user-module)))
    (for-each (lambda (name) (module-use! module (resolve-interface name)))
              '((rnrs bytevectors) (srfi srfi-1) (ice-9 match) (glider)))
    ;; Defined directly, rather than imported, because Guile already has something
    ;; called `connect` (for networking) and would print a warning.
    (for-each (lambda (c) (module-define! module (car c) (cdr c))) %commands)
    (for-each (lambda (name) (module-define! module name (not-here name))) '(wake-in wake-at))
    (module-define! module 'in #f)
    (module-define! module 'out (make-output 0 "out" 'any))
    module))

;; Read and run everything in the text, returning the last result.
;;
;; Compiling takes a few milliseconds for each form, but the result runs many times faster
;; than `eval`. That matters when a rule typed here gets called for every cell of a grid.
;; Moving a slider runs the very same text again, dozens of times a second, so the last
;; few that were compiled are remembered. All are forgotten when anything defines a macro,
;; as the others might have been compiled with an older version of it.
(define *compiled* '())     ; each one #(module text ((label . thunk) ...)), newest first
(define (run-text module text file)
  (define (run label thunk)
    (set! *label* label)
    (let ((result (call-with-values thunk (lambda results (if (null? results) (if #f #f) (car results))))))
      (set! *label* "")
      result))
  (define (same? c) (and (eq? (vector-ref c 0) module) (string=? (vector-ref c 1) text)))
  (define (macro? form)
    (match form (((or 'define-syntax 'define-syntax-rule 'define-inlinable 'use-modules 'define-record-type 'begin) . _) #t) (_ #f)))
  (match (find same? *compiled*)
    (#(_ _ steps) (fold (lambda (step _) (run (car step) (cdr step))) (if #f #f) steps))
    (#f
     (let ((port (open-input-string text)))
       (set-port-filename! port file)
       (let loop ((result (if #f #f)) (steps '()) (keep? #t))
         (let ((form (read-syntax port)))
           (if (eof-object? form)
               (begin
                 (when keep?
                   (set! *compiled* (cons (vector module text (reverse steps))
                                          (if (> (length *compiled*) 20) (take *compiled* 20) *compiled*))))
                 result)
               (let* ((plain (syntax->datum form))
                      (label (label-for plain))
                      (macro (macro? plain))
                      (thunk (load-thunk-from-memory (compile form #:to 'bytecode #:env module #:warning-level 0))))
                 (when macro (set! *compiled* '()))
                 (loop (run label thunk) (cons (cons label thunk) steps) (and keep? (not macro)))))))))))

;; `file` is only a label, for saying which line of a long entry went wrong. There's
;; no point saying "line 1" when there is only one.
(define (entry-label text) (if (string-index (string-trim-both text) #\newline) "entry" "-"))
(define (tidy message)
  (regexp-substitute/global #f "(^|\n)(Syntax error:\n)?(entry|-):([0-9]+):[0-9]+: " message 'pre 1 'post))

;; (define (f x) ...) can't be put inside a procedure and still define something for the
;; other cells. So for live cells, turn it into a call that does the same job.
(define (live-form form)
  (match form
    (('define ((? symbol? name) . arguments) . body)
     `((@ (guile) module-define!) ((@ (guile) current-module)) ',name (lambda ,arguments ,@body)))
    (('define (? symbol? name) value)
     `((@ (guile) module-define!) ((@ (guile) current-module)) ',name ,value))
    (((or 'define 'define* 'define-syntax 'define-syntax-rule 'define-values 'define-inlinable 'define-record-type 'use-modules) . _)
     (error "of the kinds of definition, only a plain (define ...) can be live"))
    (_ form)))

;; Turn a live cell into a procedure, so it's only compiled once.
;; Returns (error . procedure).
(define (glider-prepare module text)
  (let ((result
         (attempt "-"
           (lambda ()
             (let ((forms (map live-form (read-forms text))))
               (compile `(lambda () ,@(if (null? forms) '(#f) forms)) #:env module #:warning-level 0))))))
    (cons (and (car result) (tidy (car result))) (cdr result))))

;; Is this text nothing but definitions? They are what gets run again when a patch is
;; opened, so that live lines have the helpers they need.
(define (glider-definition? text)
  (let ((forms (or (false-if-exception (read-forms text)) '())))
    (and (pair? forms)
         (every (lambda (f) (and (pair? f) (memq (car f) '(define define* define-syntax define-syntax-rule define-values
                                                           define-inlinable define-record-type use-modules))))
                forms)
         #t)))

;;; Which cells depend on which? When a slider redefines `speed`, the live cells that
;;; use it should run again. We go by the words in the text: a cell depends on another
;;; if it mentions a name that the other defines. And it carries on down the chain: if
;;; `tempo` is defined using `speed`, a cell using `tempo` is affected too.

(define (words-in form)
  (cond ((symbol? form) (list form))
        ((pair? form) (append (words-in (car form)) (words-in (cdr form))))
        ((vector? form) (append-map words-in (vector->list form)))
        (else '())))

(define (names-defined form)
  (match form
    (('define-values names . _) (words-in names))
    (((or 'define 'define* 'define-syntax 'define-syntax-rule 'define-inlinable) target . _)
     (let loop ((target target)) (if (pair? target) (loop (car target)) (list target))))
    (_ '())))

(define (safe-forms text) (or (false-if-exception (read-forms text)) '()))

;; Given the text of every cell, and the position of one that has just run, returns
;; the positions of the others that depend on it.
(define (glider-affected texts changed)
  (let* ((cells (map (lambda (text n)
                       (let ((forms (safe-forms text))) (list n (append-map names-defined forms) (words-in forms))))
                     texts (iota (length texts))))
         (uses? (lambda (cell names) (any (lambda (name) (memq name (caddr cell))) names))))
    ;; Keep adding names until there are no more to add.
    (let loop ((names (cadr (list-ref cells changed))))
      (let* ((touched (filter (lambda (c) (and (not (= (car c) changed)) (uses? c names))) cells))
             (more (lset-difference eq? (delete-duplicates (append-map cadr touched)) names)))
        (if (null? more) (map car touched) (loop (append more names)))))))

(define (glider-mentions-in? text) (and (memq 'in (words-in (safe-forms text))) #t))

(define %most-output 4000)   ; letters of printed output to keep

;; Run some text, or a procedure from glider-prepare. `arriving` is the value of `in`
;; as a list of one, or () to leave it alone. `world` describes the patch, or is #f.
;; `positions` are those of the cell's controls, or #f where they can't be used.
;; Returns #(error stopped? printed emits result-text result changes controls), where the
;; result is a list of one, or () if there's nothing worth showing.
(define (glider-eval module code arriving time world positions)
  (start-run! time)
  (set! *world* world)
  (set! *changes* '())
  (set! *new-names* '())
  (set! *positions* positions)
  (set! *controls* '())
  (set! *label* "")
  (let* ((printed (open-output-string))
         (result
          (attempt (if (string? code) (entry-label code) "-")
            (lambda ()
              (when (pair? arriving) (module-define! module 'in (plain->value (car arriving))))
              (let ((v (parameterize ((current-output-port printed))
                         (save-module-excursion
                           (lambda ()
                             (set-current-module module)
                             (if (string? code) (run-text module code (entry-label code)) (code)))))))
                (cond ((unspecified? v) (vector "" '()))
                      ((page? v) (vector (page-text v) (list (page-text v))))
                      (else (vector (short v 300) (list (value->plain v))))))))))
    (let ((output (get-output-string printed)) (answer (or (cdr result) #f)))
      (set! *world* #f)
      (set! *positions* #f)
      (vector (and (car result) (tidy (car result)))
              (eq? (cdr result) 'stopped)
              (if (> (string-length output) %most-output) (string-append (substring output 0 %most-output) "...") output)
              (emitted)
              (if (vector? answer) (vector-ref answer 0) "")
              (if (vector? answer) (vector-ref answer 1) '())
              (reverse *changes*)
              (reverse *controls*)))))

;;; ---------------------------------------------------------- looking inside ---
;;; For values that C++ can't understand by itself, which arrive as a `thing`.

;; One line of text.
(define (glider-show thing)
  (let ((result (attempt "" (lambda () (short (thing-value thing) 200)))))
    (or (car result) (cdr result))))

;; Everything inside, as ((label . value) ...).
(define (glider-inspect thing)
  (define (row label value) (cons (if (string? label) label (short label 30)) (value->plain value)))
  (let ((result
         (attempt ""
           (lambda ()
             (let ((v (thing-value thing)))
               (cond
                 ((procedure? v)
                  (append
                    (list (row "name" (symbol->string (or (procedure-name v) 'nameless))))
                    (let ((words (procedure-documentation v))) (if words (list (row "about" words)) '()))
                    (let ((where (and (program? v) (program-source v 0))))
                      (if (and where (source:file where))
                          (list (row "from" (format #f "~a, line ~a" (source:file where) (+ 1 (source:line where))))) '()))))
                 ((hash-table? v)
                  (let ((rows (hash-map->list row v))) (take rows (min 200 (length rows)))))
                 ((pair? v) (list (row "first" (car v)) (row "rest" (cdr v))))
                 ((record? v)
                  (let ((type (record-type-descriptor v)))
                    (map (lambda (field) (row (symbol->string field) ((record-accessor type field) v))) (record-type-fields type))))
                 (else '())))))))
    (if (list? (cdr result)) (cdr result) '())))

;; For the tests: names people can use that nobody has explained.
(define (glider-undocumented)
  (let ((plumbing '(make-definition make-output set-face-size! document! documentation documented-names
                    attempt value->plain plain->value start-run! emitted output? thing-value)))
    (append (filter (lambda (name) (not (or (documentation name) (memq name plumbing)
                                            (string-prefix? "glider-" (symbol->string name)))))
                    (module-map (lambda (name _) name) (resolve-interface '(glider))))
            (filter (lambda (name) (not (documentation name))) (map car %commands)))))

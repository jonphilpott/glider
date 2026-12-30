;;; listener.scm - typing Scheme while a document runs.
;;;
;;; There are two places to type, and both work the same way underneath:
;;;   - a NOTEBOOK box, a page of cells with an input and an output;
;;;   - the listener PANEL (Ctrl+L), which can also see and change the whole document.
;;;
;;; The same rule applies here as in glider.scm: while your code runs, Scheme never
;;; calls into C++. The panel is handed a description of the canvas before each line,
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
  #:export (glider-setup glider-session glider-eval glider-prepare glider-definition? glider-declares? glider-affected glider-mentions-in?
            glider-keep! glider-page glider-survey glider-library-text glider-split
            glider-show glider-inspect glider-about glider-explain glider-help glider-undocumented))

;;; ------------------------------------------------------------------ pages ---
;;; What (describe ...) and friends give back: text to be shown as it is, without
;;; quotes round it.

(define-record-type page (make-page text) page? (text page-text))

(define (lines->page lines) (make-page (string-join lines "\n")))

;;; ------------------------------------------------------- the kinds of box ---
;;; A `card` says what a kind of box does. C++ supplies the cards for its own boxes.
;;; For boxes written in Scheme we read the file, without running it: the
;;; description is right there, in (doc ...), (in ...) and so on.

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

;; As in glider-read-page: the new line works round a Guile bug with a last-line comment.
(define (open-source text) (open-input-string (string-append text "\n")))

(define (read-forms string)
  (let ((port (open-source string)))
    (let loop ((forms '()))
      (let ((form (read port)))
        (if (eof-object? form) (reverse forms) (loop (cons form forms)))))))

(define (file->string file) (call-with-input-file file get-string-all #:encoding "UTF-8"))

(define (script-file name)
  (let ((file (string-append *library* "/" name ".scm")))
    (and (not (string-index name #\/)) (file-exists? file) file)))

;; These follow the same rules as the `box` macro in glider.scm.
(define (file->card name file)
  (let* ((clauses (filter pair? (map syntax->datum (glider-read-page (file->string file) file))))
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

;;; ---------------------------------------------------- the canvas, as we see it --
;;; Before each line in the panel, C++ describes the canvas on show as
;;;   (boxes wires)
;;; where a box is #(name type about inputs outputs settings inside),
;;;       a port is (name type about value), with the value left off if there is none,
;;;       a setting is (name value about),
;;;       `inside` is another (boxes wires), for a group box, or #f,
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
  (unless *world* (error "only the listener panel (Ctrl+L) can see the canvas")))

;; Names may be written 'life-1 or "life-1".
(define (->name x)
  (cond ((symbol? x) (symbol->string x))
        ((string? x) x)
        (else (error "expected a name, like 'life-1, but got" x))))

;; 'group-1/life-2 means the box life-2 inside group-1.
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

(subject! "The canvas, from the listener panel")
(document! 'boxes
  "(boxes) or (boxes 'group-1)"
  "The names of the boxes on the canvas on show, or inside a group box. Panel only.")
(define* (boxes #:optional inside)
  (need-panel)
  (map (lambda (b) (string->symbol (box-name b)))
       (car (if inside
                (or (box-inside (box-called inside)) (error "that isn't a group:" inside))
                *world*))))

(document! 'wires
  "(wires)"
  "Every wire on the canvas on show, as (from-box output to-box input). Panel only.")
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
  "Add a box and return its name, so you can write (connect (add-box 'clock) 'life-1). Works for saved groups too. Panel only.")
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

(subject! "Finding things out")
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

(document! 'help "(help)" "Where to start. The Help button, or F1, has the same and more, to browse and search.")
(define (help)
  (lines->page
    (append
      '("In a notebook, Shift+Enter runs a cell. In the panel, Enter runs the line; the up arrow brings back earlier ones."
        "The Help button, or F1, opens all of this to browse and search. Rest the mouse on a word of Scheme to see what it means."
        "(describe 'life) explains something, (apropos \"grid\") searches, (source 'life) shows the code."
        "(in freq number), (out note number), (on freq ...) and so on make the notebook a box of your own: see (describe 'on)."
        "In a notebook, `in` is the latest input. A cell's result goes to the output, or use (emit out value)."
        "(define speed (slider 1 20)) makes a slider. Live cells that use speed run again when it moves."
        "The panel (Ctrl+L) can also see and change the canvas: try (boxes)."
        "")
      (append-map (match-lambda
                    ((subject . entries)
                     (cons subject (map (match-lambda ((_ example _) (string-append "  " example))) entries))))
                  (entries-by-subject)))))

;; Every entry, as ((subject (name example explanation) ...) ...).
(define subject-order
  '("Making a box" "Controls on a page" "Grids" "Automata" "Numbers and angles" "Sequences" "Drawing" "Shapes" "Colours and lines"
    "Moving and turning" "Sound" "Audio buffers" "The canvas, from the listener panel" "Finding things out"
    "Scheme: the basics" "Scheme: lists" "Scheme: numbers" "Scheme: text"))
(define (entries-by-subject)
  (map (lambda (subject)
         (cons subject
               (filter-map (lambda (name)
                             (and (equal? subject (subject-of name))
                                  (list (symbol->string name) (car (documentation name)) (cdr (documentation name)))))
                           (documented-names))))
       subject-order))

(subject! "Making a box")
(document! 'in
  "in, or (in name type [start] [\"about\"])"
  "In a notebook, `in` is the latest value to arrive, or #f if nothing has. (in freq number) gives the page an input called freq instead, and then `freq` is the latest value. The types are any, bang, number, text, list, grid, drawing and signal.")
(document! 'out
  "out, or (out name type [\"about\"])"
  "In a notebook, `out` is its output, for (emit out value). (out note number) gives it an output called note instead. Add event or value after the type to say which it sends.")

;; The other words that say what a page does. They aren't procedures: see `declare!` below.
(for-each (match-lambda ((name example explanation) (document! name example explanation)))
  '((doc "(doc \"words\")" "On a page: what this box does, for the menu and (describe ...).")
    (setting "(setting name start [\"about\"])" "On a page: a number or text that's shown as a knob and saved with the document. Add hidden after the start to save it without showing it.")
    (state "(state name start)" "On a page: a variable that keeps its value when the code is changed and run again, unless this line is what changed. Change it with (set! name value). It isn't saved.")
    (on "(on name do-something ...)" "On a page: do this when that input or setting changes. (on (a b) ...) waits for either.")
    (on-input "(on-input do-something ...)" "On a page: do this when anything arrives at one of its own inputs.")
    (on-start "(on-start do-something ...)" "On a page: do this once, at the start.")
    (on-wake "(on-wake do-something ...)" "On a page: do this when the time asked for with wake-in or wake-at comes.")
    (on-press "(on-press (x y) do-something ...)" "On a page: the mouse was pressed on the face.")
    (on-drag "(on-drag (x y) do-something ...)" "On a page: the mouse moved while pressed.")
    (on-release "(on-release (x y) do-something ...)" "On a page: the mouse was let go.")
    (face "(face width height draw-something ...)" "On a page: a picture to show on the box, drawn again after anything happens.")
    (sound "(sound output what-to-play)" "On a page: the sound to send from a signal output. (sound (left right) what-to-play) is for stereo.")))

;;; Everyday Scheme, in a few words each. Guile's own explanations are thorough, but they
;;; are written for people who already know.
(define (document-all! subject entries)
  (subject! subject)
  (for-each (match-lambda ((name example explanation) (document! name example explanation))) entries))

(document-all! "Scheme: the basics"
  '((define "(define name value) or (define (name input ...) body ...)" "Gives something a name. With brackets round the name, it makes a function: (define (double x) (* 2 x)). The answer is whatever the last line of the body gives.")
    (lambda "(lambda (input ...) body ...)" "A function without a name, handy for giving to another function: (map (lambda (x) (* x x)) '(1 2 3)). (lambda (first . others) ...) takes any number of inputs, and others is a list.")
    (let "(let ((name value) ...) body ...)" "Names that exist only inside these brackets. The values can't refer to one another: see let*. With a name first, (let loop ((i 0)) ...), it's a loop: call (loop (+ i 1)) to go round again.")
    (let* "(let* ((name value) ...) body ...)" "Like let, but each value can use the names before it.")
    (if "(if test then else)" "One thing or the other. Only #f counts as false: 0 and the empty list are true.")
    (cond "(cond (test answer ...) ... (else answer ...))" "The answer beside the first test that's true.")
    (case "(case value ((this or-this) answer ...) ... (else answer ...))" "The answer beside the list that the value is in. The things in the lists are taken literally.")
    (when "(when test body ...)" "Do all of these, but only if the test is true.")
    (unless "(unless test body ...)" "Do all of these, but only if the test is false.")
    (and "(and a b ...)" "The last of them if all are true, or #f. It stops at the first that's false.")
    (or "(or a b ...)" "The first that's true, or #f if none are.")
    (not "(not value)" "#t if it's #f, and #f if it's anything else.")
    (begin "(begin a b ...)" "Do several things in order, where only one would fit. The answer is the last.")
    (set! "(set! name value)" "Change what a name stands for.")
    (do "(do ((i start next) ...) (finished? answer) body ...)" "A loop. (do ((i 0 (+ i 1))) ((= i 8)) ...) counts from 0 to 7.")
    (quote "'something, or (quote something)" "Exactly this, without working it out: '(1 2 3) is a list, and 'saw is a symbol.")
    (equal? "(equal? a b)" "Are they alike? Looks inside lists and text.")
    (eq? "(eq? a b)" "Are they the very same thing? Good for symbols. Use = for numbers, and equal? for everything else.")))

(document-all! "Scheme: lists"
  '((list "(list a b ...)" "A list of these.")
    (cons "(cons first rest)" "A list with one more thing on the front.")
    (car "(car list)" "The first thing in a list. The same as first.")
    (cdr "(cdr list)" "Everything in a list but the first. Say it \"could-er\".")
    (first "(first list)" "The first thing in a list. There's second, third and so on, up to tenth.")
    (last "(last list)" "The last thing in a list.")
    (length "(length list)" "How many things are in a list.")
    (list-ref "(list-ref list n)" "The thing at position n, counting from 0.")
    (null? "(null? list)" "Is it the empty list?")
    (pair? "(pair? value)" "Is it a list with something in it?")
    (append "(append list ...)" "The lists joined end to end.")
    (reverse "(reverse list)" "The list backwards.")
    (map "(map f list ...)" "Gives each thing to f, and makes a list of the answers. With several lists, f gets one from each.")
    (for-each "(for-each f list ...)" "Gives each thing to f, for what it does and not for its answers.")
    (filter "(filter test list)" "Only the things for which the test is true.")
    (fold "(fold f start list)" "Boils a list down to one thing: f gets each item and the answer so far, and gives the new answer. (fold + 0 '(1 2 3)) is 6.")
    (apply "(apply f list)" "Calls f with the things in the list as its inputs. (apply + '(1 2 3)) is 6.")
    (iota "(iota count [start [step]])" "A list of numbers: (iota 4) is (0 1 2 3).")
    (member "(member thing list)" "Is it in the list? Gives the rest of the list from there, or #f.")
    (assq-ref "(assq-ref list key)" "Looks up a symbol in a list of pairs: (assq-ref '((a . 1) (b . 2)) 'b) is 2.")
    (vector "(vector a b ...)" "Like a list, but it's quick to get at any part. You can write one as #(1 2 3).")
    (vector-ref "(vector-ref vector n)" "The thing at position n, counting from 0.")
    (vector-set! "(vector-set! vector n value)" "Changes the thing at position n.")))

(document-all! "Scheme: numbers"
  '((+ "(+ a b ...)" "Add. For sounds, use +~.")
    (- "(- a b ...)" "Take away. (- a) is minus a.")
    (* "(* a b ...)" "Multiply. For sounds, use *~.")
    (/ "(/ a b ...)" "Divide. (/ 1 3) is exactly a third. Write (/ 1 3.) for 0.333, which is quicker to work with.")
    (= "(= a b ...)" "Are the numbers equal?")
    (< "(< a b ...)" "Is each smaller than the next? There's also >, <= and >=.")
    (quotient "(quotient a b)" "How many whole times b goes into a.")
    (remainder "(remainder a b)" "What's left over from that. It has the same sign as a.")
    (modulo "(modulo a b)" "What's left over, going round like a clock: (modulo -1 12) is 11.")
    (floor "(floor x)" "The whole number below. 2.7 gives 2.0: see inexact->exact.")
    (round "(round x)" "The nearest whole number.")
    (abs "(abs x)" "Without the minus sign.")
    (min "(min a b ...)" "The smallest.")
    (max "(max a b ...)" "The largest.")
    (sqrt "(sqrt x)" "Square root.")
    (expt "(expt a b)" "a to the power b.")
    (sin "(sin angle)" "Goes from 0 up to 1, down to -1 and back in one turn. Angles are in radians: see deg.")
    (cos "(cos angle)" "Like sin, but starts at 1.")
    (random "(random n)" "A random number from 0 up to, but not including, n. (random 10) is a whole number, and (random 1.0) a fraction.")
    (inexact->exact "(inexact->exact x)" "Turns 2.0 into 2, which counting and list-ref insist on.")
    (exact->inexact "(exact->inexact x)" "Turns 1/3 into 0.333.")
    (logbit? "(logbit? n number)" "Is bit n of the number a 1? Bit 0 is the units, bit 1 the twos, bit 2 the fours.")))

(document-all! "Scheme: text"
  '((string-append "(string-append a b ...)" "Pieces of text joined together.")
    (number->string "(number->string n)" "A number as text.")
    (string->symbol "(string->symbol text)" "Text as a symbol: \"saw\" gives saw.")
    (symbol->string "(symbol->string symbol)" "A symbol as text.")
    (format "(format #f \"text ~a\" value ...)" "Text with values put in it, one for each ~a. ~,2f is a number with two places after the point.")
    (display "(display value)" "Prints it. In a notebook, it appears under the cell.")))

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

(subject! "Controls on a page")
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
  "In a notebook: puts the working face of another box on the page. It must be on the same canvas.")
(define (show box) (control! "show" (->name box)))

;;; --------------------------------------------------------------- sessions ---
;;; Each notebook has a module of its own: a private set of names. So two notebooks
;;; can both define `rule` without treading on each other.

(define %commands
  `((boxes . ,boxes) (wires . ,wires) (value . ,value) (set . ,set) (send . ,send) (connect . ,connect)
    (disconnect . ,disconnect) (add-box . ,add-box) (remove-box . ,remove-box) (rename . ,rename) (move . ,move)
    (describe . ,describe) (apropos . ,apropos) (source . ,source) (help . ,help)
    (slider . ,slider) (toggle . ,toggle) (choice . ,choice) (show . ,show)))

;; A cell runs once and is gone, so it can't ask to be woken later. But (on-start ...) and the
;; others on the same page can, and they see the same names.
(define (only-in-box name procedure)
  (lambda args
    (if (glider-in-box?) (apply procedure args)
        (error (format #f "~a only works inside (on-start ...), (on-wake ...) and so on" name)))))

;; Defined directly, rather than imported, because Guile already has something called
;; `connect` (for networking) and would print a warning.
;; An output here is known by its name, not a number, as C++ may not have seen it yet.
(define %page-names
  `(,@%commands
    (wake-in . ,(only-in-box 'wake-in wake-in))
    (wake-at . ,(only-in-box 'wake-at wake-at))
    (in . #f)
    (out . ,(make-output "out" "out" 'any))))

(define (glider-session)
  (let ((module (make-fresh-user-module)))
    (for-each (lambda (name) (module-use! module (resolve-interface name)))
              '((rnrs bytevectors) (srfi srfi-1) (ice-9 match) (glider)))
    (for-each (lambda (c) (module-define! module (car c) (cdr c))) %page-names)
    module))

;;; ---------------------------------------------------------- declarations ---
;;; (in ...), (setting ...) and (on ...) say what sort of box the page is. That takes two
;;; steps:
;;;   1. As a cell runs, each input, output, setting and state in it becomes a variable,
;;;      just as if by `define`. So cells further down can use them. See `declare!`.
;;;   2. After that, `glider-page` gathers the declarations from every cell, and makes a
;;;      box of them all.

(define signal-in (@@ (glider) signal-in))   ; (@@ reaches things that a module keeps to itself.)
(define *cell* #f)           ; the number of the cell that's running, or #f in the panel

;; What each page has declared: #(name cell what), where `what` is there to see if it has
;; changed since. Kept in the page's module, under a name nobody will type.
(define (declared module) (module-ref module '%declared '()))
(define (declared! module entries) (module-define! module '%declared entries))
(define (entry-name e) (vector-ref e 0))
(define (entry-cell e) (vector-ref e 1))

;; The name that a declaration makes, as a list of one, or ().
(define (name-declared form)
  (match form
    (((or 'in 'out 'setting 'state) (? symbol? name) . _) (if (glider-declaration? form) (list name) '()))
    (_ '())))

;; No longer declared. Give the name back whatever meaning it had: (setting length 5) hides
;; Scheme's own `length` only for as long as it's on the page. The variable itself has to
;; stay, as code that's already compiled goes straight to it.
(define (undeclare! module entry)
  (let* ((name (entry-name entry)) (variable (module-local-variable module name))
         (usual (or (let ((c (assq name %page-names))) (and c (make-variable (cdr c))))
                    (any (lambda (used) (module-variable used name)) (module-uses module)))))
    (when variable
      (if (and usual (variable-bound? usual))
          (variable-set! variable (variable-ref usual))
          (variable-unset! variable)))
    (declared! module (delq entry (declared module)))))

;; This cell is about to run, and now declares only `names`.
(define (tidy-cell! module names)
  (for-each (lambda (e) (when (and (eqv? (entry-cell e) *cell*) (not (memq (entry-name e) names))) (undeclare! module e)))
            (declared module)))

;; Only these cells are still on the page.
(define (glider-keep! module cells)
  (for-each (lambda (e) (unless (memv (entry-cell e) cells) (undeclare! module e))) (declared module)))

(define (declare! module form)
  (define (evaluate form) (compile form #:env module #:warning-level 0))
  (unless *cell* (error (format #f "(~a ...) belongs in a notebook, or a file in the library" (car (syntax->datum form)))))
  (syntax-case form ()
    ((_ name-given . more)
     (pair? (name-declared (syntax->datum form)))
     (let* ((plain (syntax->datum form)) (kind (car plain)) (name (cadr plain)) (rest (cddr plain))
            (type (and (memq kind '(in out)) (car rest)))
            ;; Where's the start value? A lone string after an input's type is its
            ;; description, unless it's a text input. The `box` macro has the same rule.
            (start (case kind
                     ((setting state) (syntax-case #'more () ((start . _) #'start) (_ #f)))
                     ((in) (syntax-case #'more ()
                             ((_ start) (not (and (string? (syntax->datum #'start)) (not (eq? type 'text)))) #'start)
                             ((_ start _ . _) #'start)
                             (_ #f)))
                     (else #f)))
            (what (list kind type (and start (syntax->datum start))))
            (old (find (lambda (e) (eq? (entry-name e) name)) (declared module))))
       (when (and old (not (eqv? (entry-cell old) *cell*)))
         (error (format #f "another cell on this page already has an input, output, setting or state called ~a" name)))
       ;; The same as last time? Then leave it be, with whatever is in it.
       (unless (and old (equal? (vector-ref old 2) what))
         (let ((value (cond ((eq? kind 'out) (make-output (symbol->string name) (symbol->string name) type))
                            ((eq? type 'signal) (signal-in (symbol->string name)))
                            (start (evaluate start))
                            (else #f))))
           (module-define! module name value)
           (declared! module (cons (vector name *cell* what) (if old (delq old (declared module)) (declared module))))))))
    ;; The others have nothing to do yet.
    (_ #f)))
;; For live cells, which are compiled into a procedure.
(define (declare-here! form) (declare! (current-module) form))

;; (define freq 3) when there's an (in freq ...) would only cause confusion.
(define (check-definition module form)
  (for-each (lambda (name)
              (when (find (lambda (e) (eq? (entry-name e) name)) (declared module))
                (error (format #f "~a is already an input, output, setting or state of this page. To change it, use (set! ~a ...)" name name))))
            (names-defined form)))

;; Make a box of everything the page declares. `cells` are their numbers and `texts` what's
;; in them. Returns (error . #f), or (#f . #(parts what-happens-at-the-start)).
(define (glider-page module cells texts)
  (attempt "cell:"
    (lambda ()
      (let ((declarations
             (append-map (lambda (cell text)
                           (filter (lambda (form) (glider-declaration? (syntax->datum form)))
                                   (glider-read-page text (format #f "cell:~a" cell))))
                         cells texts)))
        (vector (glider-page-parts module declarations)
                (object->string (filter (lambda (f) (eq? (car f) 'on-start)) (map syntax->datum declarations))))))))

;; Read and run everything in the text, returning the last result.
;;
;; Compiling takes a few milliseconds for each form, but the result runs many times faster
;; than `eval`. That matters when a rule typed here gets called for every cell of a grid.
;; Moving a slider runs the very same text again, dozens of times a second, so the last
;; few that were compiled are remembered. All are forgotten when anything defines a macro,
;; as the others might have been compiled with an older version of it.
(define *compiled* '())     ; each one #(module text ((label . thunk) ...) names-declared), newest first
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
    (#(_ _ steps names)
     (tidy-cell! module names)
     (fold (lambda (step _) (run (car step) (cdr step))) (if #f #f) steps))
    (#f
     (let* ((forms (glider-read-page text file))
            (names (append-map (lambda (f) (name-declared (syntax->datum f))) forms)))
       (tidy-cell! module names)
       (let loop ((forms forms) (result (if #f #f)) (steps '()) (keep? #t))
         (if (null? forms)
             (begin
               (when keep?
                 (set! *compiled* (cons (vector module text (reverse steps) names)
                                        (if (> (length *compiled*) 20) (take *compiled* 20) *compiled*))))
               result)
             (let* ((form (car forms))
                    (plain (syntax->datum form))
                    (label (label-for plain))
                    (macro (macro? plain))
                    (thunk (if (glider-declaration? plain)
                               (lambda () (declare! module form) (if #f #f))
                               (load-thunk-from-memory (compile form #:to 'bytecode #:env module #:warning-level 0))))
                    (thunk (if (null? (names-defined plain)) thunk
                               (lambda () (check-definition module plain) (thunk)))))
               (when macro (set! *compiled* '()))
               (loop (cdr forms) (run label thunk) (cons (cons label thunk) steps) (and keep? (not macro))))))))))

;; `file` is only a label, for saying which line of a long entry went wrong. There's
;; no point saying "line 1" when there is only one.
(define (entry-label text) (if (string-index (string-trim-both text) #\newline) "entry" "-"))
(define (tidy message)
  (regexp-substitute/global #f "(^|\n)(Syntax error:\n)?(entry|-):([0-9]+):[0-9]+: " message 'pre 1 'post))

;; (define (f x) ...) can't be put inside a procedure and still define something for the
;; other cells. So for live cells, turn it into a call that does the same job.
(define (live-form form)
  (match form
    ((? glider-declaration?) `((@@ (glider listener) declare-here!) ',form))
    (('define ((? symbol? name) . arguments) . body)
     `((@ (guile) module-define!) ((@ (guile) current-module)) ',name (lambda ,arguments ,@body)))
    (('define (? symbol? name) value)
     `((@ (guile) module-define!) ((@ (guile) current-module)) ',name ,value))
    (((or 'define 'define* 'define-syntax 'define-syntax-rule 'define-values 'define-inlinable 'define-record-type 'use-modules) . _)
     (error "of the kinds of definition, only a plain (define ...) can be live"))
    (_ form)))

;; Turn a live cell into a procedure, so it's only compiled once.
;; Returns (error . procedure).
(define (glider-prepare module text cell)
  (set! *cell* cell)
  (let ((result
         (attempt "-"
           (lambda ()
             (let* ((plain (map syntax->datum (glider-read-page text "-")))
                    (forms (map live-form plain)))
               (tidy-cell! module (append-map name-declared plain))
               (for-each (lambda (form) (check-definition module form)) plain)
               (compile `(lambda () ,@(if (null? forms) '(#f) forms)) #:env module #:warning-level 0))))))
    (cons (and (car result) (tidy (car result))) (cdr result))))

(define (definition? form)
  (match form
    (((or 'define 'define* 'define-syntax 'define-syntax-rule 'define-values 'define-inlinable 'define-record-type 'use-modules) . _) #t)
    (_ #f)))
(define (safe-forms text) (or (false-if-exception (map syntax->datum (glider-read-page text "-"))) '()))

;; Does this text only define and declare things? That's what gets run again when a document is
;; opened, so that the page works. So does anything else that shares a cell with a
;; declaration.
(define (glider-definition? text)
  (let ((forms (safe-forms text)))
    (or (any glider-declaration? forms) (and (pair? forms) (every definition? forms)))))
(define (glider-declares? text) (any glider-declaration? (safe-forms text)))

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

;; The words that matter to a form at the moment it RUNS, and never again. If one of them
;; changes later, whatever the form worked out is out of date. (define tempo (* 2 speed)) does
;; its sum once, so that's `speed`. But (define (twice) (* 2 speed)) only remembers what to do,
;; and looks `speed` up afresh each time it's called, so it can't go out of date. Nor can
;; declarations, such as (on ...), as the box that the page makes looks after those.
(define (words-used-once form)
  (match form
    (((or 'define 'define*) (_ . _) . _) '())
    (('define _ ((or 'lambda 'lambda* 'case-lambda) . _)) '())
    (((or 'define-syntax 'define-syntax-rule 'define-inlinable) . _) '())
    ;; Not the name being defined, or two cells that define `x` would seem to use each other.
    (((or 'define 'define-values) _ . value) (words-in value))
    (_ (if (glider-declaration? form) '() (words-in form)))))

;; Given the text of every cell, and the position of one that has just run, returns
;; (position . outdated?) for each of the others that depend on it. outdated? says whether what
;; it last worked out may be wrong now, supposing that it isn't run again.
(define (glider-affected texts changed)
  (let* ((cells (map (lambda (text n)
                       (let ((forms (safe-forms text))) (list n (append (append-map names-defined forms) (append-map name-declared forms)) (words-in forms))))
                     texts (iota (length texts))))
         (uses? (lambda (cell names) (any (lambda (name) (memq name (caddr cell))) names))))
    ;; Keep adding names until there are no more to add.
    (let loop ((names (cadr (list-ref cells changed))))
      (let* ((touched (filter (lambda (c) (and (not (= (car c) changed)) (uses? c names))) cells))
             (more (lset-difference eq? (delete-duplicates (append-map cadr touched)) names)))
        (if (null? more)
            (map (lambda (c)
                   (let ((once (append-map words-used-once (safe-forms (list-ref texts (car c))))))
                     (cons (car c) (any (lambda (name) (and (memq name once) #t)) names))))
                 touched)
            (loop (append more names)))))))

(define (glider-mentions-in? text) (and (memq 'in (words-in (remove glider-declaration? (safe-forms text)))) #t))

;; What part does each cell play in the box that the page makes? Returns, for each,
;;   #(declares? feeds? listens names face? sound?)
;; feeds?: does it define something that the declarations use? Then the sound and the face
;;   need another look after it runs.
;; listens: the inputs and settings that it uses, even if only through other cells. If it's
;;   live, it runs when they change.
;; names: the inputs and settings declared here, whose knobs appear under this cell.
(define (glider-survey texts)
  (let* ((cells (map safe-forms texts))
         (declarations (map (lambda (forms) (filter glider-declaration? forms)) cells))
         (ordinary (map (lambda (forms) (remove glider-declaration? forms)) cells))
         (defines (map (lambda (forms) (append-map names-defined forms)) ordinary))
         (uses (map words-in ordinary))
         (common? (lambda (a b) (any (lambda (x) (memq x b)) a)))
         ;; Everything that `words` lead to, by way of definitions.
         (reach (lambda (words)
                  (let loop ((words (delete-duplicates words)))
                    (let ((more (lset-difference eq?
                                  (delete-duplicates (append-map (lambda (d u) (if (common? d words) u '())) defines uses)) words)))
                      (if (null? more) words (loop (append more words)))))))
         (needed (reach (words-in declarations)))
         (knobs (map (lambda (forms) (append-map (lambda (f) (if (memq (car f) '(in setting)) (name-declared f) '())) forms))
                     declarations))
         (all-knobs (concatenate knobs))
         (text (lambda (names) (map symbol->string names)))
         (has? (lambda (word forms) (any (lambda (f) (eq? (car f) word)) forms))))
    (map (lambda (declared defined used names)
           (vector (pair? declared)
                   (common? defined needed)
                   (if (null? all-knobs) '() (let ((words (reach used))) (text (filter (lambda (n) (memq n words)) all-knobs))))
                   (text names)
                   (has? 'face declared)
                   (has? 'sound declared)))
         declarations defines uses knobs)))

;;; ------------------------------------------------- to the library and back ---

;; Every form in the text, as (form . its-source), where the source includes any comments
;; just before it.
(define (forms-with-source text)
  (let ((port (open-source text)) (bytes (string->utf8 text)))
    (let loop ((from 0) (found '()))
      (let ((form (read port)))
        (if (eof-object? form)
            (reverse found)
            (let ((to (ftell port)) (part (make-bytevector (- (ftell port) from))))
              (bytevector-copy! bytes from part 0 (- to from))
              (loop to (cons (cons form (string-trim-both (utf8->string part))) found))))))))

;; A page as a file for the library: what it declares and defines, with its text as comments.
;; Each cell is (text? source . positions-of-controls). There are no sliders in the library,
;; but a setting does the same job. Returns (error . text).
(define (glider-library-text cells)
  (define (comment text) (string-join (map (lambda (line) (string-trim-right (string-append ";; " line))) (string-split text #\newline)) "\n"))
  (define (number n) (let ((e (inexact->exact n))) (object->string (if (integer? e) e n))))
  (define (code source positions)
    (define (take!) (if (null? positions) 0 (let ((p (car positions))) (set! positions (cdr positions)) p)))
    (define (keep piece)
      (match (car piece)
        (('define (? symbol? name) ('slider . _)) (format #f "(setting ~a ~a)" name (number (take!))))
        (('define (? symbol? name) ('toggle . _)) (format #f "(define ~a ~a)" name (if (zero? (take!)) "#f" "#t")))
        (('define (? symbol? name) ('choice options . _)) (format #f "(define ~a (list-ref ~s ~a))" name options (number (take!))))
        ((or ('box . _) (? glider-declaration?) (? definition?)) (cdr piece))
        (_ #f)))
    (let* ((pieces (forms-with-source source)) (kept (filter-map keep pieces)))
      (when (and (pair? positions) (pair? kept))
        (error "the library has no sliders or menus, and can only make a setting of one on its own, such as (define speed (slider 1 20))"))
      ;; As it was written, if possible, with its blank lines and so on.
      (if (equal? kept (map cdr pieces)) (string-trim-both source) (string-join kept "\n"))))
  (attempt "-"
    (lambda ()
      (string-append
        (string-join
          (filter (lambda (s) (not (string-null? s)))
                  (map (match-lambda ((text? source . positions)
                                      (if text? (if (string-null? (string-trim-both source)) "" (comment source)) (code source positions))))
                       cells))
          "\n\n")
        "\n"))))

;; The other way: divide a file into cells, at the blank lines that aren't inside anything.
;; Returns ((text? . source) ...).
(define (glider-split text)
  (define lines (list->vector (string-split text #\newline)))
  (define inside (make-vector (+ 1 (vector-length lines)) #f))   ; is the START of this line within a form?
  (define (blank? s) (string-null? (string-trim-both s)))
  (define (finish chunk cells)
    (cond ((null? chunk) cells)
          ;; Nothing but ;; comments is text.
          ((every (lambda (l) (string-prefix? ";;" l)) chunk)
           (cons (cons #t (string-join (map (lambda (l) (string-trim (string-trim l #\;) #\space)) (reverse chunk)) "\n")) cells))
          (else (cons (cons #f (string-join (reverse chunk) "\n")) cells))))
  (let ((port (open-source text)))
    (let loop ()
      (let ((form (read-syntax port)))
        (unless (eof-object? form)
          (let ((from (assq-ref (or (syntax-source form) '()) 'line)))
            (when from
              (do ((i (+ from 1) (+ i 1))) ((> i (port-line port))) (vector-set! inside i #t))))
          (loop)))))
  (let loop ((i 0) (chunk '()) (cells '()))
    (cond ((= i (vector-length lines)) (reverse (finish chunk cells)))
          ((and (blank? (vector-ref lines i)) (not (vector-ref inside i))) (loop (+ i 1) '() (finish chunk cells)))
          (else (loop (+ i 1) (cons (vector-ref lines i) chunk) cells)))))

(define %most-output 4000)   ; letters of printed output to keep

;; Run some text, or a procedure from glider-prepare. `arriving` is the value of `in`
;; as a list of one, or () to leave it alone. `world` describes the canvas, or is #f.
;; `positions` are those of the cell's controls, or #f where they can't be used.
;; `cell` is the number of the cell, or #f for a line in the panel.
;; Returns #(error stopped? printed emits result-text result changes controls), where the
;; result is a list of one, or () if there's nothing worth showing.
(define* (glider-eval module code arriving time world positions #:optional cell)
  (set! *cell* cell)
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
;; (What's in a cell of a grid comes as it is, and not wrapped up as a thing.)
(define (glider-show thing)
  (let ((result (attempt "" (lambda () (short (if (thing? thing) (thing-value thing) thing) 200)))))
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

;; What one word of someone's Scheme means, for the help that appears as they work. Returns
;; (example . explanation), or #f. `module` is the page it's on, or #f. `quoted?` says it was
;; written 'like-this.
(define *manual* (make-hash-table))    ; what earlier searches found, as (example . explanation)
;; With no page, look among everything a library box can use.
(define (glider-explain module name quoted?)
  (define symbol (string->symbol name))
  ;; Guile's manual, if it has anything. An entry looks like this:
  ;;    - Scheme Procedure: string-pad s len [chr]
  ;;        Take that characters from...
  ;; Searching takes several milliseconds, so remember what it said.
  (define (from-manual)
    (or (hashq-ref *manual* symbol)
        (let* ((found (search-documentation-files symbol))
               (lines (if (string? found) (string-split (string-trim-both found) #\newline) '("")))
               (heading (string-match "^- [^:]*: (.*)$" (car lines)))
               (words (lambda (lines) (string-join (map string-trim-both lines) " "))))
          (hashq-set! *manual* symbol
                      (if heading
                          (cons (string-append "(" (match:substring heading 1) ")") (words (cdr lines)))
                          (cons #f (words lines))))
          (hashq-ref *manual* symbol))))
  ;; (name a b [c] [#:d] ...), going by the procedure itself.
  (define (call f)
    (let* ((all (or (procedure-arguments f) '()))
           (get (lambda (key) (or (assq-ref all key) '())))
           (rest (assq-ref all 'rest)))
      (string-append "(" (string-join
                           (append (list name)
                                   (map (lambda (a) (short a 40)) (get 'required))
                                   (map (lambda (a) (format #f "[~a]" (short a 40))) (get 'optional))
                                   (map (lambda (k) (format #f "[~s]" (car k))) (get 'keyword))
                                   (cond ((not rest) '()) ((eq? rest '_) '("...")) (else (list (format #f "~a ..." rest))))))
                     ")")))
  (define (explain variable ours?)
    (let ((v (and variable (variable-bound? variable) (variable-ref variable))))
      (cond ((or (not variable) (not (variable-bound? variable)) (macro? v)) #f)
            ((and ours? (procedure? v) (not (output? v)))
             (cons (call v) (or (procedure-documentation v) "Defined on this page.")))
            ((procedure? v)
             (let ((manual (from-manual)))
               (cons (or (car manual) (call v)) (or (procedure-documentation v) (cdr manual)))))
            (ours? (cons name (if (output? v) "An output of this page." (string-append "Now " (short v 200) "."))))
            (else (cons name (short v 200))))))
  (let ((result
         (attempt ""
           (lambda ()
             (cond
               (quoted? (let ((card (find-card name)))
                          (and card (cons name (string-append "A kind of box. " (card-about card))))))
               ;; 1. The page's own names come first, as they hide any others.
               ((and module (module-local-variable module symbol)) => (lambda (v) (explain v #t)))
               ;; 2. Then what we've written about, and 3. whatever Guile has.
               ((documentation symbol))
               (else (explain (module-variable (or module (resolve-module '(glider))) symbol) #f)))))))
    (cdr (if (car result) '(#f . #f) result))))

;; Everything there is to know, for the Help window: (things-to-call . boxes). The first is
;; as in entries-by-subject, and each box is (name explanation ports-and-settings).
(define (glider-help)
  (cons (entries-by-subject)
        (map (lambda (c)
               (list (card-name c) (card-about c)
                     (string-join (cdr (string-split (page-text (describe-card c)) #\newline)) "\n")))
             (all-cards))))

;; For the tests: names people can use that nobody has explained.
(define (glider-undocumented)
  (let ((plumbing '(make-definition make-output set-face-size! document! subject! subject-of documentation documented-names
                    attempt value->plain plain->value start-run! emitted output? thing? thing-value)))
    (append (filter (lambda (name) (not (or (documentation name) (memq name plumbing)
                                            (string-prefix? "glider-" (symbol->string name)))))
                    (module-map (lambda (name _) name) (resolve-interface '(glider))))
            (filter (lambda (name) (not (documentation name))) (map car %commands))
            ;; Entries that Help wouldn't show, for want of a subject.
            (filter (lambda (name) (not (member (subject-of name) subject-order))) (documented-names)))))

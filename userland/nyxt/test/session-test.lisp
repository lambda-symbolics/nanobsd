;;;; Check that Nyxt reopens the buffers of the last session. The test opens
;;;; pages, quits, starts Nyxt again and checks the restored buffers. Run it
;;;; with run-session-test.sh, which makes the pages.

(require "asdf")
(load "/root/.local/share/ocicl/ocicl-runtime.lisp")
(setf (symbol-value (find-symbol "*DOWNLOAD*" "OCICL-RUNTIME")) nil)
(defvar cl-user::*nyxt-tree*
  (uiop:ensure-directory-pathname (or (uiop:getenv "NYXT") "/root/common-lisp/nyxt")))
(push (lambda (name)
        (let ((name (asdf:coerce-name name)))
          (when (or (string= name "nyxt") (uiop:string-prefix-p "nyxt/" name))
            (merge-pathnames "nyxt.asd" cl-user::*nyxt-tree*))))
      asdf:*system-definition-search-functions*)
(asdf:load-asd (merge-pathnames "libraries/nasdf/nasdf.asd" cl-user::*nyxt-tree*))
(asdf:load-asd (merge-pathnames "nyxt.asd" cl-user::*nyxt-tree*))
(asdf:load-system :nyxt/gecko)

(in-package :nyxt-user)

;;; The test does not open Kagi Small Web at startup. See the configuration.
(defvar *small-web-url* nil)

(defvar *failures* 0)

(defvar *session-path* nil
  "The path of the session file, which is known after the first start.")

(defun report (control &rest arguments)
  (format t "~&TEST: ~?~%" control arguments)
  (finish-output))

(defun check (name value)
  "Report the check NAME as passed if VALUE is true, and as failed otherwise."
  (unless value
    (incf *failures*))
  (report "~:[FAIL~;PASS~] ~a" value name)
  value)

(defun wait-for (seconds predicate)
  (loop repeat (* 10 seconds)
        until (ignore-errors (funcall predicate))
        do (sleep 0.1))
  (ignore-errors (funcall predicate)))

(defun page (name)
  (format nil "file:///var/tmp/ngtest/pages/~a.html" name))

(defun find-page (name)
  "Return the buffer whose URL starts with the URL of the page NAME."
  (find-if (lambda (buffer)
             (uiop:string-prefix-p (page name) (render-url (url buffer))))
           (buffer-list)))

(defun loaded-p (buffer)
  (eq (nyxt::status buffer) :finished))

(defun waiting-p (buffer)
  "Return true if BUFFER has not loaded anything and has no Firefox tab."
  (and (eq (nyxt::status buffer) :unloaded)
       (null (nyxt/renderer/gecko::handle buffer))))

(defun read-session ()
  "Return the entries of the session file on disk."
  (sleep 1)
  (with-open-file (stream *session-path*)
    (let ((*read-eval* nil)
          (*package* (find-package :nyxt)))
      (read stream))))

(defun session-titles ()
  (mapcar (lambda (entry) (getf entry :title)) (read-session)))

(defun current-entry-url ()
  (getf (find-if (lambda (entry) (getf entry :current)) (read-session)) :url))

(defun title-p (buffer title)
  (equal title (title buffer)))

(defun first-session ()
  "Open pages, change them and quit."
  (nyxt:start :urls (list (page "a")) :no-auto-config t)
  (setf *session-path* (files:expand (nyxt::session-file *browser*)))
  (let ((a (find-page "a"))
        (b (make-buffer :url (page "b")))
        (c (make-buffer :url (page "c")))
        (private (make-nosave-buffer :url (page "private"))))
    (wait-for 15 (lambda () (every #'loaded-p (list a b c private))))
    (set-current-buffer b)
    (wait-for 5 (lambda () (title-p b "Page B")))
    (report "session: ~s" (read-session))
    (check "the session has the three buffers, newest first"
           (equal '("Page C" "Page B" "Page A") (session-titles)))
    (check "the buffer that is shown is the current entry"
           (equal (page "b") (current-entry-url)))
    ;; Title changes after the first one are not written.
    (let ((written (file-write-date *session-path*)))
      (sleep 1.5)
      (ffi-buffer-evaluate-javascript b "document.title = 'Ticker 1'; 1")
      (sleep 1.5)
      (ffi-buffer-evaluate-javascript b "document.title = 'Ticker 2'; 1")
      (wait-for 5 (lambda () (title-p b "Ticker 2")))
      (check "Nyxt gets the new titles" (title-p b "Ticker 2"))
      (check "a title change without a new URL does not write the file"
             (= written (file-write-date *session-path*))))
    ;; A new URL writes the file, and so does the first title after it.
    (ffi-buffer-evaluate-javascript b "location.hash = 'two'; 1")
    (wait-for 5 (lambda () (search "#two" (render-url (url b)))))
    (ffi-buffer-evaluate-javascript b "document.title = 'Page B two'; 1")
    (wait-for 5 (lambda () (title-p b "Page B two")))
    (report "session: ~s" (read-session))
    (check "a new URL is written"
           (equal (format nil "~a#two" (page "b")) (current-entry-url)))
    (check "the first title after a new URL is written"
           (equal '("Page C" "Page B two" "Page A") (session-titles)))
    (ffi-buffer-delete c)
    (check "a deleted buffer leaves the session"
           (equal '("Page B two" "Page A") (session-titles))))
  (nyxt:quit)
  (sleep 3)
  (report "session after quit: ~s" (read-session))
  (check "the buffers stay in the session file after quit"
         (equal '("Page B two" "Page A") (session-titles))))

(defun second-session ()
  "Start without a URL and check the restored buffers."
  (nyxt:start :no-auto-config t)
  (let ((a (find-page "a"))
        (b (find-page "b")))
    (check "the two buffers are restored"
           (and a b (= 2 (length (buffer-list)))))
    (check "the current buffer of the last session is shown"
           (eq b (buffer (current-window))))
    (wait-for 15 (lambda () (loaded-p b)))
    (check "the shown buffer loads its page" (loaded-p b))
    (check "the shown buffer has the URL of the last session"
           (equal (format nil "~a#two" (page "b")) (render-url (url b))))
    (check "the other buffer waits" (waiting-p a))
    (check "the other buffer has the title of the last session"
           (title-p a "Page A"))
    (set-current-buffer a)
    (wait-for 15 (lambda () (loaded-p a)))
    (check "the other buffer loads its page when it is shown" (loaded-p a)))
  ;; The sleep lets late load events arrive before the quit. A load event
  ;; after the quit stops the test, because Nyxt runs from the REPL here.
  (sleep 3)
  (nyxt:quit)
  (sleep 3))

(defun third-session ()
  "Start with a URL and check that the restored buffers wait."
  (nyxt:start :urls (list (page "c")) :no-auto-config t)
  (let ((a (find-page "a"))
        (b (find-page "b"))
        (c (find-page "c")))
    (check "the URL given at startup is shown"
           (and c (eq c (buffer (current-window)))))
    (check "the restored buffers are kept"
           (and a b (= 3 (length (buffer-list)))))
    (wait-for 15 (lambda () (loaded-p c)))
    (check "the restored buffers wait" (and (waiting-p a) (waiting-p b))))
  (sleep 3)
  (nyxt:quit)
  (sleep 3))

(handler-bind ((error (lambda (condition)
                        (report "ERROR ~a" condition)
                        (sb-debug:print-backtrace :count 30)
                        (uiop:quit 1))))
  (first-session)
  (second-session)
  (third-session)
  (report "~a failed checks" *failures*)
  (report "done"))
(uiop:quit 0)

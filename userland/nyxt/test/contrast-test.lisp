;;;; Check the contrast of all Nyxt pages and of the status, message and prompt
;;;; buffers on the Gecko renderer. Run it with run-contrast-test.sh.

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

(defvar *dir* "/var/tmp/ngtest/")

(defun report (control &rest arguments)
  (format t "~&TEST: ~?~%" control arguments)
  (finish-output))

(defun mhcu (&rest arguments)
  (let ((output (uiop:run-program (cons "/usr/local/bin/mhcu" arguments)
                                  :output :string :error-output :output
                                  :ignore-error-status t)))
    (report "mhcu ~{~a~^ ~} -> ~a" arguments (string-trim '(#\Newline) output))
    output))

(defun shot (name)
  (mhcu "shot" (format nil "~a~a.png" *dir* name) "1"))

(defun wait-for (seconds predicate)
  (loop repeat (* 10 seconds)
        until (ignore-errors (funcall predicate))
        do (sleep 0.1))
  (ignore-errors (funcall predicate)))

(defun page-buffer ()
  (let ((window (current-window)))
    (and window (buffer window))))

(defun page-url ()
  (let ((buffer (page-buffer)))
    (and buffer (render-url (url buffer)))))

(defun state ()
  (report "state ~a"
          (njson:encode (nyxt/renderer/gecko::call* :state)))
  (report "last input ~a"
          (let ((input (second (first nyxt/renderer/gecko::*recent-inputs*))))
            (and input (njson:encode input))))
  (report "handles ~a"
          (let ((entries '()))
            (maphash (lambda (handle object)
                       (push (format nil "~a=~a" handle (type-of object)) entries))
                     nyxt/renderer/gecko::*buffers*)
            entries))
  (mhcu "focused"))

(defun load-page (url)
  (ffi-buffer-load (page-buffer) (quri:uri url))
  (wait-for 20 (lambda () (search (subseq url 0 (min 12 (length url))) (page-url))))
  (sleep 3))

(defvar *contrast-js* (uiop:read-file-string (str:concat *dir* "contrast.js")))
(defvar *failures* 0)

(defun contrast (name buffer base)
  "Report the elements of BUFFER whose contrast is below 3."
  (let* ((code (format nil "~a(~s, 3)" *contrast-js* base))
         (json (handler-case (ffi-buffer-evaluate-javascript buffer code)
                 (error (condition)
                   (report "~a: evaluation error ~a" name condition)
                   nil)))
         (entries (and (stringp json) (njson:decode json))))
    (report "~a: ~a low-contrast elements" name (length entries))
    (loop for entry across (coerce entries 'vector)
          do (incf *failures*)
             (report "  ~a ~a ~s fg ~a bg ~a ratio ~a"
                     (njson:jget "state" entry) (njson:jget "element" entry)
                     (njson:jget "text" entry) (njson:jget "fg" entry)
                     (njson:jget "bg" entry) (njson:jget "ratio" entry)))))

(defun theme-background ()
  (theme:background-color (theme *browser*)))

(defvar *input-times* '())
(defvar *input-results* '())

(defun time-inputs ()
  "Record the time that Nyxt takes for each input request."
  (sb-int:encapsulate 'nyxt/renderer/gecko::handle-input 'timing
                      (lambda (function message)
                        (let ((start (get-internal-real-time)))
                          (prog1 (let ((result (funcall function message)))
                                   (push result *input-results*)
                                   result)
                            (push (/ (- (get-internal-real-time) start)
                                     (/ internal-time-units-per-second 1000.0))
                                  *input-times*))))))

(defun report-input-times ()
  (let ((times (sort (copy-list *input-times*) #'<)))
    (if times
        (report "key times in ms: n ~a min ~,1f median ~,1f max ~,1f"
                (length times) (first times) (nth (floor (length times) 2) times)
                (car (last times)))
        (report "no key times"))))

(defun internal-pages ()
  (append
   (loop for symbol being the hash-keys of nyxt::*nyxt-url-commands*
         unless (or (str:starts-with-p "DESCRIBE-" (symbol-name symbol))
                    (member (symbol-name symbol) '("RANDOM-NUMBER") :test #'string=))
           collect (nyxt-url symbol))
   (list (nyxt-url 'describe-function :fn 'nyxt:echo)
         (nyxt-url 'describe-variable :variable 'nyxt:*browser*)
         (nyxt-url 'describe-class :class 'nyxt:buffer)
         (nyxt-url 'describe-package :package :theme)
         (nyxt-url 'describe-slot :class 'nyxt:buffer :name 'nyxt:url))
   (let ((page (find-symbol "LIST-BUFFERS" :nyxt/mode/buffer-listing)))
     (when (and page (find-symbol "LIST-BUFFERS-GRID" :nyxt/mode/buffer-listing))
       (list (nyxt-url page :view "grid"))))))

(defun check-panels ()
  "Open each panel of `nyxt::*panels*', check the contrast and close it."
  (dolist (entry (and (boundp 'nyxt::*panels*) (symbol-value 'nyxt::*panels*)))
    (destructuring-bind (class title command) entry
      (declare (ignore class))
      (let ((panel (handler-case (funcall command (current-window) t)
                     (error (condition)
                       (report "panel ~a: error ~a" title condition)
                       nil))))
        (when panel
          (sleep 3)
          (contrast (format nil "panel ~a" title) panel (theme-background))
          (shot (format nil "panel-~a" (str:replace-all " " "-" (string-downcase title))))
          (handler-case (funcall command (current-window) nil)
            (error (condition)
              (report "panel ~a: close error ~a" title condition)))
          (sleep 1))))))

(defun run-contrast-tests ()
  (report "loaded example.com: ~a" (wait-for 30 (lambda () (search "example.com" (page-url)))))
  (report "log4cl watcher thread: ~a" (symbol-value (find-symbol "*WATCHER-THREAD*" "LOG4CL-IMPL")))
  (report "threads: ~{~a~^, ~}" (mapcar #'bt:thread-name (bt:all-threads)))
  (time-inputs)
  (make-buffer :url (quri:uri "https://example.org/"))
  (make-buffer :url (quri:uri "https://example.net/"))
  (sleep 5)
  (echo "A message in the message buffer.")
  (sleep 1)
  (shot "contrast1")
  (contrast "status" (status-buffer (current-window)) (theme-background))
  (contrast "message" (nyxt::message-buffer (current-window)) (theme-background))
  (mhcu "key" "ctrl+l")
  (wait-for 10 (lambda () (nyxt::active-prompt-buffers (current-window))))
  (sleep 1)
  (mhcu "type" "exa")
  (sleep 2)
  (shot "contrast2")
  (contrast "prompt" (first (nyxt::active-prompt-buffers (current-window))) (theme-background))
  (mhcu "key" "Escape")
  (sleep 1)
  (load-page "file:///var/tmp/ngtest/input.html")
  (mhcu "move" "200" "52")
  (mhcu "down" "left") (sleep 0.2) (mhcu "up" "left") (sleep 1)
  (setf *input-times* '() *input-results* '())
  (mhcu "type" "the quick brown fox jumps over the lazy dog")
  (sleep 2)
  (report-input-times)
  (report "consumed keys: ~a of ~a" (count-if #'identity *input-results*) (length *input-results*))
  (report "typed ~s" (ffi-buffer-evaluate-javascript (page-buffer) "document.querySelector('input').value"))
  (dolist (url (internal-pages))
    (load-page (render-url url))
    (contrast (render-url url) (page-buffer) "Canvas"))
  (load-page (render-url (nyxt-url 'common-settings)))
  (shot "contrast3")
  ;; Some pages open a prompt, such as the prompt of show-annotation.
  (loop repeat 5
        while (nyxt::active-prompt-buffers (current-window))
        do (mhcu "key" "Escape")
           (sleep 1))
  (check-panels)
  (report "low-contrast elements in all: ~a" *failures*))

(handler-bind ((error (lambda (condition)
                        (report "ERROR ~a" condition)
                        (sb-debug:print-backtrace :count 30)
                        (uiop:quit 1))))
  (mhcu "key" "Shift_L")
  (nyxt:start :urls (quote ("https://example.com/")) :no-auto-config t)
  (run-contrast-tests)
  (report "quitting")
  (nyxt:quit)
  (sleep 3)
  (report "done"))
(uiop:quit 0)

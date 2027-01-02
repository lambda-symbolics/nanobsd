;;;; Check that Nyxt and other Wayland programs share the clipboard. Run it
;;;; with run-clip-test.sh.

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


(defun shell (&rest command)
  (string-trim '(#\Newline)
               (uiop:run-program command :output :string :ignore-error-status t
                                         :error-output nil)))

(handler-bind ((error (lambda (condition)
                        (report "ERROR ~a" condition)
                        (sb-debug:print-backtrace :count 30)
                        (uiop:quit 1))))
  (mhcu "key" "Shift_L")
  (nyxt:start :urls (quote ("https://example.com/")) :no-auto-config t)
  (wait-for 30 (lambda () (search "example.com" (page-url))))
  (report "backend ~a, available ~a" (cl-clipboard:backend) (cl-clipboard:available-p))
  (nyxt::copy-to-clipboard "copied by nyxt")
  (sleep 1)
  (report "wl-paste after a copy by Nyxt: ~s" (shell "wl-paste" "-n"))
  (uiop:launch-program '("wl-copy" "copied by wl-copy"))
  (sleep 1)
  (report "Nyxt after wl-copy: ~s" (nyxt::clipboard-text))
  (uiop:launch-program '("sh" "-c" "wl-copy -t image/png < /var/tmp/ngtest/contrast1.png"))
  (sleep 1)
  (report "types after an image copy: ~s" (shell "wl-paste" "-l"))
  (report "Nyxt text after an image copy: ~s" (nyxt::clipboard-text))
  (report "quitting")
  (nyxt:quit)
  (sleep 3)
  (report "done"))
(uiop:quit 0)

;;;; Check that the keyboard focus stays in the prompt of switch-buffer while
;;;; the prompt shows other buffers. Run it with run-switch-test.sh.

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

(defvar *pages* "/var/tmp/ngtest/switch/")

(defvar *titles* '("Alpha" "Beta" "Nyxt manual"))

(defvar *failures* 0)

(defun report (control &rest arguments)
  (format t "~&TEST: ~?~%" control arguments)
  (finish-output))

(defun check (name value)
  "Report the check NAME as passed if VALUE is true, and as failed otherwise."
  (unless value
    (incf *failures*))
  (report "~:[FAIL~;PASS~] ~a" value name)
  value)

(defun mhcu (&rest arguments)
  (uiop:run-program (cons "/usr/local/bin/mhcu" arguments)
                    :output :string :error-output :output
                    :ignore-error-status t))

(defun wait-for (seconds predicate)
  (loop repeat (* 10 seconds)
        until (ignore-errors (funcall predicate))
        do (sleep 0.1))
  (ignore-errors (funcall predicate)))

(defun page-url (title)
  (format nil "file://~a~(~a~).html" *pages* (substitute #\- #\Space title)))

(defun write-pages ()
  (ensure-directories-exist *pages*)
  (dolist (title *titles*)
    (with-open-file (stream (subseq (page-url title) (length "file://"))
                            :direction :output :if-exists :supersede)
      (format stream "<!DOCTYPE html><title>~a</title><p>~a</p>~%" title title))))

(defun buffer-titled (title)
  (find title (buffer-list) :key #'title :test #'string=))

(defun switch-prompt ()
  (find "Switch to buffer" (nyxt::active-prompt-buffers (current-window))
        :key #'prompter:prompt :test #'string=))

(defun describe-focus (when)
  (let* ((window (current-window))
         (keyboard (nyxt::keyboard-buffer window))
         (prompt (switch-prompt)))
    (report "~a: keyboard buffer ~a, shown page ~s, prompt input ~s, prompt view focused ~a"
            when
            (and keyboard (type-of keyboard))
            (title (buffer window))
            (and prompt (prompter:input prompt))
            (and prompt (ffi-focused-p prompt)))))

(defun run-switch-tests ()
  (check "all pages loaded"
         (wait-for 60 (lambda () (every #'buffer-titled *titles*))))
  (set-current-buffer (buffer-titled "Alpha"))
  (sleep 2)
  (mhcu "key" "ctrl+space")
  (wait-for 10 (lambda () (nyxt::active-prompt-buffers (current-window))))
  (sleep 2)
  (mhcu "type" "switch-buffer")
  (sleep 2)
  (mhcu "key" "Return")
  (check "the prompt Switch to buffer is open" (wait-for 10 #'switch-prompt))
  (sleep 2)
  (describe-focus "before typing")
  ;; Type one key at a time, so the prompt shows another buffer before the
  ;; next key arrives.
  (loop for character across "manual"
        do (mhcu "type" (string character))
           (sleep 1)
           (describe-focus (format nil "after ~s" character)))
  (let ((window (current-window))
        (prompt (switch-prompt)))
    (check "the prompt input is \"manual\""
           (and prompt (equal (prompter:input prompt) "manual")))
    (check "the keyboard buffer is the prompt"
           (eq (nyxt::keyboard-buffer window) prompt))
    (check "the prompt view has the focus in Firefox"
           (and prompt (ffi-focused-p prompt))))
  (mhcu "key" "Return")
  (sleep 2)
  (check "the shown page is \"Nyxt manual\" after Return"
         (equal (title (buffer (current-window))) "Nyxt manual"))
  (check "the page has the keyboard after Return"
         (eq (nyxt::keyboard-buffer (current-window)) (buffer (current-window))))
  ;; Choose with the arrow keys, then cancel with Escape.
  (mhcu "key" "ctrl+space")
  (wait-for 10 (lambda () (nyxt::active-prompt-buffers (current-window))))
  (sleep 2)
  (mhcu "type" "switch-buffer")
  (sleep 2)
  (mhcu "key" "Return")
  (check "the prompt Switch to buffer is open again" (wait-for 10 #'switch-prompt))
  (sleep 2)
  (dotimes (i 2)
    (mhcu "key" "Down")
    (sleep 1)
    (describe-focus (format nil "after Down ~a" (1+ i))))
  (let ((window (current-window)))
    (check "the prompt shows another page after Down"
           (not (equal (title (buffer window)) "Nyxt manual")))
    (check "the keyboard buffer is the prompt after Down"
           (eq (nyxt::keyboard-buffer window) (switch-prompt))))
  (mhcu "key" "Escape")
  (sleep 2)
  (check "the shown page is \"Nyxt manual\" again after Escape"
         (equal (title (buffer (current-window))) "Nyxt manual"))
  (check "the page has the keyboard after Escape"
         (eq (nyxt::keyboard-buffer (current-window)) (buffer (current-window)))))

(handler-bind ((error (lambda (condition)
                        (report "ERROR ~a" condition)
                        (sb-debug:print-backtrace :count 30)
                        (uiop:quit 1))))
  (write-pages)
  (mhcu "key" "Shift_L")
  (nyxt:start :urls (mapcar #'page-url *titles*) :no-auto-config t)
  (run-switch-tests)
  (report "~a failed checks" *failures*)
  (nyxt:quit)
  (sleep 3)
  (report "done"))
(uiop:quit 0)

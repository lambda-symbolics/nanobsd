;;;; Check that the keys of Nyxt work wherever the keyboard focus is, and that
;;;; Firefox does not show a tab that Nyxt does not show. Run it with
;;;; run-focus-test.sh.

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

(defvar *pages* "/var/tmp/ngtest/focus/")

(defvar *failures* 0)

(defvar *origin* '(0 0)
  "The position of the Nyxt window on the screen, as a list of X and Y.")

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
  (string-trim '(#\Newline #\Space)
               (uiop:run-program (cons "/usr/local/bin/mhcu" arguments)
                                 :output :string :error-output :output
                                 :ignore-error-status t)))

(defun wait-for (seconds predicate)
  (loop repeat (* 10 seconds)
        until (ignore-errors (funcall predicate))
        do (sleep 0.1))
  (ignore-errors (funcall predicate)))

(defun page-url (name)
  (format nil "file://~a~a.html" *pages* name))

(defun write-pages ()
  (ensure-directories-exist *pages*)
  (with-open-file (stream (format nil "~aalpha.html" *pages*)
                          :direction :output :if-exists :supersede)
    (format stream "<!DOCTYPE html><title>Alpha</title>~
<p style='font-size: 40px'><a href='beta.html' target='_blank'>Beta</a></p>~%"))
  (with-open-file (stream (format nil "~abeta.html" *pages*)
                          :direction :output :if-exists :supersede)
    (format stream "<!DOCTYPE html><title>Beta</title><input autofocus>~%")))

(defun firefox-window ()
  "Return the state of the first Firefox window, as given by the bridge."
  (aref (gethash "windows" (nyxt/renderer/gecko::call :state)) 0))

(defun firefox-focus ()
  "Return the handle of the view that has the focus in Firefox, or NIL."
  (gethash "focusedBuffer" (firefox-window)))

(defun firefox-selected-tab ()
  "Return the handle of the selected tab in Firefox."
  (loop for tab across (gethash "tabs" (firefox-window))
        when (eq t (gethash "selected" tab))
          return (gethash "buffer" tab)))

(defun firefox-tab-count ()
  (length (gethash "tabs" (firefox-window))))

(defun shown-buffer ()
  (buffer (current-window)))

(defun page-handle ()
  (nyxt/renderer/gecko::handle (shown-buffer)))

(defun keyboard-buffer ()
  (nyxt::keyboard-buffer (current-window)))

(defun prompt-open-p ()
  (nyxt::active-prompt-buffers (current-window)))

(defun window-origin ()
  (let* ((json (mhcu "windows"))
         (x (search "\"x\":" json))
         (y (search "\"y\":" json)))
    (list (parse-integer json :start (+ x 4) :junk-allowed t)
          (parse-integer json :start (+ y 4) :junk-allowed t))))

(defun click-in (buffer x y)
  "Click at X and Y in the view of BUFFER."
  (let ((rect (find buffer (nyxt::window-screen-rects (current-window))
                    :key #'nyxt::screen-rect-buffer)))
    (mhcu "click"
          (princ-to-string (+ (first *origin*) (nyxt::screen-rect-x rect) x))
          (princ-to-string (+ (second *origin*) (nyxt::screen-rect-y rect) y)))
    (sleep 1)))

(defun show (page)
  "Show PAGE with the keyboard focus in it."
  (set-current-buffer page)
  (sleep 1))

(defun check-ctrl-l (name)
  "Check that one C-l opens a prompt. Close the prompt with Escape."
  (mhcu "key" "ctrl+l")
  (check name (wait-for 3 #'prompt-open-p))
  (mhcu "key" "Escape")
  (wait-for 3 (lambda () (not (prompt-open-p))))
  (sleep 1))

(defun check-ctrl-t (name)
  "Check that one C-t makes a Nyxt buffer and shows it in Nyxt and in Firefox.
Delete the buffer afterwards."
  (let ((before (buffer-list)))
    (mhcu "key" "ctrl+t")
    (wait-for 5 (lambda () (set-difference (buffer-list) before)))
    (sleep 1)
    (let ((new (set-difference (buffer-list) before)))
      (check (format nil "~a: one new buffer" name) (= 1 (length new)))
      (check (format nil "~a: the new buffer shows nyxt://new" name)
             (and new (string= (render-url (url (first new))) "nyxt://new")))
      (check (format nil "~a: Nyxt shows the new buffer" name)
             (and new (eq (shown-buffer) (first new))))
      (check (format nil "~a: Firefox shows the new buffer" name)
             (equal (firefox-selected-tab) (page-handle)))
      (dolist (buffer new)
        (ffi-buffer-delete buffer))
      (sleep 1))))

(defun run-focus-tests ()
  (check "the page Alpha is loaded"
         (wait-for 60 (lambda () (find "Alpha" (buffer-list) :key #'title :test #'string=))))
  (sleep 3)
  (setf *origin* (window-origin))
  (let ((alpha (find "Alpha" (buffer-list) :key #'title :test #'string=))
        (window (current-window)))
    (show alpha)
    (check-ctrl-l "one C-l in the page opens a prompt")
    (check-ctrl-t "C-t in the page")
    ;; C-M-down moves the keyboard to the status bar. The keys of the page
    ;; work there.
    (show alpha)
    (mhcu "key" "ctrl+alt+Down")
    (check "C-M-down moves the keyboard to the status bar"
           (wait-for 3 (lambda () (eq (keyboard-buffer) (status-buffer window)))))
    (check-ctrl-l "one C-l in the status bar opens a prompt")
    (show alpha)
    (mhcu "key" "ctrl+alt+Down")
    (wait-for 3 (lambda () (eq (keyboard-buffer) (status-buffer window))))
    (check-ctrl-t "C-t in the status bar")
    ;; A click on the status bar or on the message bar gives the keyboard to
    ;; the bar.
    (show alpha)
    (click-in (status-buffer window) 500 17)
    (check "a click on the status bar gives it the keyboard"
           (eq (keyboard-buffer) (status-buffer window)))
    (check-ctrl-l "one C-l after a click on the status bar opens a prompt")
    (show alpha)
    (click-in (message-buffer window) 200 8)
    (check "a click on the message bar gives it the keyboard"
           (eq (keyboard-buffer) (message-buffer window)))
    (check-ctrl-l "one C-l after a click on the message bar opens a prompt")
    (show alpha)
    (click-in (message-buffer window) 200 8)
    (check-ctrl-t "C-t in the message bar")
    ;; Tab does not move the focus into a Nyxt view.
    (show alpha)
    (let ((views (list (nyxt/renderer/gecko::handle (status-buffer window))
                       (nyxt/renderer/gecko::handle (message-buffer window))
                       (nyxt/renderer/gecko::prompt-view window)))
          (focused '()))
      (dotimes (i 6)
        (mhcu "key" "Tab")
        (sleep 0.5)
        (push (firefox-focus) focused))
      (report "the focus after each Tab: ~s" (reverse focused))
      (check "Tab does not move the focus into a Nyxt view"
             (notany (lambda (handle) (member handle views :test #'equal)) focused)))
    (check-ctrl-l "one C-l after Tab opens a prompt")
    ;; A Firefox key that Nyxt does not bind in a prompt does nothing.
    (show alpha)
    (mhcu "key" "ctrl+space")
    (wait-for 3 #'prompt-open-p)
    (sleep 1)
    (let ((tabs (firefox-tab-count))
          (buffers (length (buffer-list))))
      (report "C-t is bound in the prompt: ~a"
              (keymaps:lookup-key "C-t" (nyxt::current-keymaps
                                         (nyxt::current-prompt-buffer window))))
      (mhcu "key" "ctrl+t")
      (sleep 2)
      (check "C-t in a prompt opens no Firefox tab" (= tabs (firefox-tab-count)))
      (check "C-t in a prompt makes no buffer" (= buffers (length (buffer-list)))))
    (mhcu "key" "Escape")
    (wait-for 3 (lambda () (not (prompt-open-p))))
    (sleep 1)
    ;; A link that opens a new tab shows the new buffer in Nyxt.
    (show alpha)
    (let ((before (buffer-list)))
      (click-in alpha 40 40)
      (wait-for 5 (lambda () (set-difference (buffer-list) before)))
      (sleep 2)
      (let ((new (first (set-difference (buffer-list) before))))
        (check "the link makes a buffer" new)
        (check "Nyxt shows the buffer of the link" (and new (eq (shown-buffer) new)))
        (check "Firefox shows the buffer that Nyxt shows"
               (equal (firefox-selected-tab) (page-handle)))
        (check "the page of the link has the keyboard"
               (and new (eq (keyboard-buffer) new)))
        ;; Shift and an arrow key select text in an input.
        (when new
          (mhcu "type" "abcd")
          (sleep 0.5)
          (mhcu "key" "shift+Left")
          (mhcu "key" "shift+Left")
          (sleep 1)
          (check "shift+Left selects text in an input"
                 (let ((length (ps-eval :buffer new
                                 (let ((element (ps:@ document active-element)))
                                   (- (ps:@ element selection-end)
                                      (ps:@ element selection-start))))))
                   (and (numberp length) (= length 2))))
          (check "the input keeps the keyboard after shift+Left"
                 (eq (keyboard-buffer) new)))))
    (check "Firefox has one tab for each buffer"
           (= (firefox-tab-count) (length (buffer-list))))))

(handler-bind ((error (lambda (condition)
                        (report "ERROR ~a" condition)
                        (sb-debug:print-backtrace :count 30)
                        (uiop:quit 1))))
  (write-pages)
  (mhcu "key" "Shift_L")
  (nyxt:start :urls (list (page-url "alpha")) :no-auto-config t)
  (run-focus-tests)
  (report "~a failed checks" *failures*)
  (nyxt:quit)
  (sleep 3)
  (report "done"))
(uiop:quit 0)

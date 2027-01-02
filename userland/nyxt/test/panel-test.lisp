;;;; Check the panels of Nyxt on the Gecko renderer. The test opens two panels,
;;;; resizes one, moves one to the other side of the page, clicks into a panel
;;;; and closes both. Run it with run-panel-test.sh.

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

(defun shot (name)
  (mhcu "shot" (format nil "~a~a.png" *dir* name) "1"))

(defun wait-for (seconds predicate)
  (loop repeat (* 10 seconds)
        until (ignore-errors (funcall predicate))
        do (sleep 0.1))
  (ignore-errors (funcall predicate)))

(defun window-state ()
  "Return the state of the first window in the bridge."
  (let ((windows (njson:jget "windows" (nyxt/renderer/gecko::call* :state))))
    (and windows (plusp (length windows)) (elt windows 0))))

(defun bridge-panels ()
  "Return the panels of the first window in the bridge, from left to right.
Each panel is a list of the handle, the side, the hidden flag, the x position
and the width."
  (let ((panels (njson:jget "panels" (window-state))))
    (sort (map 'list
               (lambda (panel)
                 (let ((rect (njson:jget "rect" panel)))
                   (list (njson:jget "buffer" panel)
                         (njson:jget "side" panel)
                         (njson:jget "hidden" panel)
                         (round (elt rect 0))
                         (round (elt rect 2)))))
               (or panels #()))
          #'< :key #'fourth)))

(defun shown-panels ()
  (remove-if #'third (bridge-panels)))

(defun page-rect ()
  "Return the x position and the width of the selected tab."
  (let ((tab (find-if (lambda (tab) (njson:jget "selected" tab))
                      (coerce (njson:jget "tabs" (window-state)) 'list))))
    (and tab
         (let ((rect (njson:jget "rect" tab)))
           (list (round (elt rect 0)) (round (elt rect 2)))))))

(defun nyxt-row ()
  "Return the handles of the shown panels in the order of Nyxt."
  (mapcar #'nyxt/renderer/gecko::handle
          (remove-if-not #'nyxt::visible-p
                         (nyxt::panel-visual-row (nyxt::panel-buffers (current-window))))))

(defun panel-js (panel code)
  (handler-case (ffi-buffer-evaluate-javascript panel code)
    (error (condition)
      (report "evaluation error in ~a: ~a" panel condition)
      nil)))

(defun loaded-p (panel fragment)
  (and (search fragment (render-url (url panel)))
       (eq (nyxt::status panel) :finished)))

(defun run-panel-tests ()
  (check "the page loaded"
         (wait-for 30 (lambda ()
                        (search "example.com" (render-url (url (buffer (current-window))))))))
  (sleep 2)
  (let* ((window (current-window))
         (page-before (page-rect))
         (history (nyxt/mode/history::toggle-buffer-history-panel window)))
    (report "page before panels: ~a" page-before)
    (check "the buffer history panel loaded"
           (wait-for 20 (lambda () (loaded-p history "list-buffer-history"))))
    (sleep 2)
    (report "panels: ~a page: ~a" (bridge-panels) (page-rect))
    (check "one panel is shown on the left"
           (let ((panels (shown-panels)))
             (and (= 1 (length panels)) (string= "left" (second (first panels))))))
    (check "the panel is 320 pixels wide plus the line"
           (<= 320 (fifth (first (shown-panels))) 321))
    (check "the page is right of the panel"
           (>= (first (page-rect)) 320))
    (check "the panel has the title bar of Nyxt"
           (wait-for 10 (lambda ()
                          (panel-js history "!!document.getElementById('nyxt-panel-chrome')"))))
    (panel-js history "window.nyxtTestMark = 42; 42")
    (let ((hotkeys (nyxt/mode/hotkeys::toggle-hotkeys-panel window)))
      (check "the hotkeys panel loaded"
             (wait-for 20 (lambda () (loaded-p hotkeys "hotkeys"))))
      (sleep 2)
      (report "panels: ~a page: ~a" (bridge-panels) (page-rect))
      (check "two panels are shown"
             (= 2 (length (shown-panels))))
      (check "the panels are in the order of Nyxt"
             (equal (mapcar #'first (shown-panels)) (nyxt-row)))
      (shot "panels1")
      ;; The width of a panel is limited to half of the window. The panel is
      ;; narrowed twice first, so that it can be widened by a full step.
      (nyxt::narrow-panel hotkeys)
      (nyxt::narrow-panel hotkeys)
      (sleep 1)
      (let ((width (fifth (find (nyxt/renderer/gecko::handle hotkeys) (shown-panels)
                                :key #'first :test #'equal))))
        (nyxt::widen-panel hotkeys)
        (sleep 1)
        (check "widen-panel makes the panel 32 pixels wider"
               (= (+ width 32)
                  (fifth (find (nyxt/renderer/gecko::handle hotkeys) (shown-panels)
                               :key #'first :test #'equal)))))
      ;; The test window is about 600 pixels wide. The buffer history panel
      ;; is narrowed, so that the page has room between the two panels.
      (loop repeat 4 do (nyxt::narrow-panel history))
      ;; Move the buffer history panel to the right of the page.
      (loop repeat 3
            until (eq :right (nyxt::side history))
            do (nyxt::shift-panel history :right)
               (sleep 1))
      (report "panels: ~a page: ~a" (bridge-panels) (page-rect))
      (check "the buffer history panel is on the right"
             (string= "right" (second (find (nyxt/renderer/gecko::handle history)
                                            (shown-panels)
                                            :key #'first :test #'equal))))
      (check "the panels are in the order of Nyxt after the move"
             (equal (mapcar #'first (shown-panels)) (nyxt-row)))
      (check "the moved panel keeps its document"
             (equal 42 (panel-js history "window.nyxtTestMark ?? null")))
      (check "the page is between the panels"
             (destructuring-bind (x width) (page-rect)
               (let ((left (find "left" (shown-panels) :key #'second :test #'string=))
                     (right (find "right" (shown-panels) :key #'second :test #'string=)))
                 (and left right
                      (>= x (+ (fourth left) (fifth left)))
                      (<= (+ x width) (fourth right))))))
      (report "layout: ~a" (njson:encode (njson:jget "layout" (window-state))))
      (shot "panels2")
      ;; A click into the hotkeys panel gives it the keyboard.
      (let ((panel (find (nyxt/renderer/gecko::handle hotkeys) (shown-panels)
                         :key #'first :test #'equal)))
        (mhcu "move" (princ-to-string (+ (fourth panel) 40)) "300")
        (sleep 0.3)
        (mhcu "down" "left") (sleep 0.1) (mhcu "up" "left")
        (sleep 1)
        (check "a click into the panel gives the panel the keyboard"
               (eq hotkeys (nyxt::keyboard-buffer window))))
      ;; Toggling closes a panel.
      (nyxt/mode/history::toggle-buffer-history-panel window)
      (sleep 1)
      (check "toggling the buffer history panel closes it"
             (equal (list (nyxt/renderer/gecko::handle hotkeys))
                    (mapcar #'first (bridge-panels))))
      (nyxt/mode/hotkeys::toggle-hotkeys-panel window)
      (sleep 1)
      (report "panels: ~a page: ~a" (bridge-panels) (page-rect))
      (check "no panel is left"
             (null (bridge-panels)))
      (check "the page has its width again"
             (equal page-before (page-rect))))))

(handler-bind ((error (lambda (condition)
                        (report "ERROR ~a" condition)
                        (sb-debug:print-backtrace :count 30)
                        (uiop:quit 1))))
  (mhcu "key" "Shift_L")
  (nyxt:start :urls (quote ("https://example.com/")) :no-auto-config t)
  (run-panel-tests)
  (report "~a failed checks" *failures*)
  (nyxt:quit)
  (sleep 3)
  (report "done"))
(uiop:quit 0)

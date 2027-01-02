;;;; Check that a touchpad pinch zooms the page as in Firefox, and that
;;;; C-button4 still runs the Nyxt command. Run it with run-pinch-test.sh.
;;;;
;;;; The pinch is made by nsIDOMWindowUtils.sendNativeTouchpadPinch in the
;;;; Firefox window. The script runs through Marionette, which is enabled by
;;;; the variables MOZ_MARIONETTE and MOZ_REMOTE_ALLOW_SYSTEM_ACCESS.

(require "asdf")
(require "sb-bsd-sockets")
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

(defvar *pages* "/var/tmp/ngtest/pinch/")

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
  (string-trim '(#\Newline #\Space)
               (uiop:run-program (cons "/usr/local/bin/mhcu" arguments)
                                 :output :string :error-output :output
                                 :ignore-error-status t)))

(defun wait-for (seconds predicate)
  (loop repeat (* 10 seconds)
        until (ignore-errors (funcall predicate))
        do (sleep 0.1))
  (ignore-errors (funcall predicate)))

(defun write-pages ()
  (ensure-directories-exist *pages*)
  (with-open-file (stream (format nil "~azoom.html" *pages*)
                          :direction :output :if-exists :supersede)
    (format stream "<!DOCTYPE html><title>Zoom</title>~
<body style='margin: 0'>~{<p style='font-size: 20px'>Line ~a</p>~}</body>~%"
            (loop for i from 1 to 100 collect i))))

;;; A Marionette client. A message is its length in bytes, a colon and the
;;; JSON text.

(defvar *marionette* nil
  "The stream of the connection to Marionette.")

(defvar *marionette-id* 0)

(defun marionette-read ()
  "Read one message from Marionette and return it decoded."
  (let ((length 0))
    (loop for byte = (read-byte *marionette*)
          until (= byte (char-code #\:))
          do (setf length (+ (* 10 length) (- byte (char-code #\0)))))
    (let ((octets (make-array length :element-type '(unsigned-byte 8))))
      (read-sequence octets *marionette*)
      (njson:decode (sb-ext:octets-to-string octets :external-format :utf-8)))))

(defun marionette-socket ()
  "Return a socket connected to Marionette on port 2828, or NIL."
  (let ((socket (make-instance 'sb-bsd-sockets:inet-socket :type :stream :protocol :tcp)))
    (handler-case (progn (sb-bsd-sockets:socket-connect socket #(127 0 0 1) 2828)
                         socket)
      (error ()
        (sb-bsd-sockets:socket-close socket)
        nil))))

(defun marionette-connect ()
  "Connect to Marionette and start a session in the chrome context."
  (let ((socket (loop repeat 300
                      thereis (marionette-socket)
                      do (sleep 0.1))))
    (setf *marionette* (sb-bsd-sockets:socket-make-stream
                        socket :input t :output t :buffering :full
                               :element-type '(unsigned-byte 8)))
    (marionette-read)
    (marionette "WebDriver:NewSession" "{}")
    (marionette "Marionette:SetContext" "{\"value\":\"chrome\"}")))

(defun marionette (command parameters)
  "Send COMMAND with PARAMETERS, a JSON text, and return the result.
Signal an error if Marionette reports one."
  (let* ((text (format nil "[0,~d,~a,~a]" (incf *marionette-id*)
                       (njson:encode command) parameters))
         (octets (sb-ext:string-to-octets text :external-format :utf-8)))
    (write-sequence (sb-ext:string-to-octets (format nil "~d:" (length octets))
                                             :external-format :utf-8)
                    *marionette*)
    (write-sequence octets *marionette*)
    (finish-output *marionette*))
  (let ((answer (marionette-read)))
    (when (hash-table-p (elt answer 2))
      (error "Marionette ~a: ~a" command (njson:encode (elt answer 2))))
    (elt answer 3)))

(defun chrome-script (script)
  "Run SCRIPT in the chrome context. SCRIPT calls the function in its last
argument with the result."
  (gethash "value"
           (marionette "WebDriver:ExecuteAsyncScript"
                       (format nil "{\"script\":~a,\"args\":[]}" (njson:encode script)))))

(defparameter *pinch-script* "
const resolve = arguments[arguments.length - 1];
const win = Services.wm.getMostRecentWindow('navigator:browser');
const rect = win.gBrowser.selectedBrowser.getBoundingClientRect();
const ratio = win.devicePixelRatio;
const x = Math.round((win.mozInnerScreenX + rect.left + rect.width / 2) * ratio);
const y = Math.round((win.mozInnerScreenY + rect.top + rect.height / 2) * ratio);
const utils = win.windowUtils;
const steps = [[0, 1]];
for (let i = 1; i <= 10; i++) {
  steps.push([1, 1 + i / 10]);
}
steps.push([2, 2]);
let index = 0;
function next() {
  if (index === steps.length) {
    resolve([x, y, Math.round(rect.left + rect.width / 2),
             Math.round(rect.top + rect.height / 2)]);
    return;
  }
  const [phase, scale] = steps[index++];
  utils.sendNativeTouchpadPinch(phase, scale, x, y, 0);
  win.setTimeout(next, 30);
}
next();
")

(defun window-origin ()
  "Return the position of the Nyxt window on the screen, as a list of X and Y."
  (let* ((json (mhcu "windows"))
         (x (search "\"x\":" json))
         (y (search "\"y\":" json)))
    (list (parse-integer json :start (+ x 4) :junk-allowed t)
          (parse-integer json :start (+ y 4) :junk-allowed t))))

(defun zoom-buffer ()
  (find "Zoom" (buffer-list) :key #'title :test #'string=))

(defun visual-scale (buffer)
  "Return the scale of the visual viewport of BUFFER."
  (ps-eval :buffer buffer (ps:@ window visual-viewport scale)))

(defun run-pinch-tests ()
  (check "the page Zoom is loaded" (wait-for 60 #'zoom-buffer))
  (sleep 3)
  (let ((buffer (zoom-buffer)))
    (set-current-buffer buffer)
    (sleep 1)
    (marionette-connect)
    (report "the zoom before the pinch: ~a, the visual scale: ~a"
            (ffi-buffer-zoom-ratio buffer) (visual-scale buffer))
    (let ((point (chrome-script *pinch-script*)))
      (report "the pinch was made at ~a" (coerce point 'list))
      (sleep 2)
      (let ((zoom (ffi-buffer-zoom-ratio buffer))
            (scale (visual-scale buffer)))
        (report "the zoom after the pinch: ~a, the visual scale: ~a" zoom scale)
        (check "a pinch does not run a Nyxt zoom command" (= zoom 1))
        (check "a pinch zooms the visual viewport" (and (numberp scale) (> scale 1.2))))
      ;; A wheel click with the Control key held is C-button4 in Nyxt, which
      ;; runs zoom-page.
      (let ((origin (window-origin)))
        (mhcu "scroll" (princ-to-string (+ (first origin) (elt point 2)))
              (princ-to-string (+ (second origin) (elt point 3)))
              "-1" "--mods" "ctrl"))
      (sleep 2)
      (let ((zoom (ffi-buffer-zoom-ratio buffer)))
        (report "the zoom after C-button4: ~a" zoom)
        (check "C-button4 runs zoom-page" (> zoom 1))))))

(handler-bind ((error (lambda (condition)
                        (report "ERROR ~a" condition)
                        (sb-debug:print-backtrace :count 30)
                        (uiop:quit 1))))
  (write-pages)
  (mhcu "key" "Shift_L")
  (nyxt:start :urls (list (format nil "file://~azoom.html" *pages*)) :no-auto-config t)
  (run-pinch-tests)
  (report "~a failed checks" *failures*)
  (nyxt:quit)
  (sleep 3)
  (report "done"))
(uiop:quit 0)

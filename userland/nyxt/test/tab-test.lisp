;;;; Check that the new buffer button of the status bar is aligned with the
;;;; close buttons of the tabs, and that its plus is drawn with whole pixels.
;;;; Run it with run-tab-test.sh. The screen is saved as /var/tmp/ngtest/tabs.png.
;;;;
;;;; The pixels of the status bar are read with drawSnapshot in the chrome
;;;; context, through Marionette.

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

(load (merge-pathnames "marionette.lisp" *load-truename*))

(defvar *pages* "/var/tmp/ngtest/tabs/")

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
  (dolist (name '("One" "Two"))
    (with-open-file (stream (format nil "~a~(~a~).html" *pages* name)
                            :direction :output :if-exists :supersede)
      (format stream "<!DOCTYPE html><title>~a</title><p>~a</p>~%" name name))))

(defun element-rects ()
  "Return a list of the rectangles of the new buffer button and of the close
buttons of the selected tab and of another tab in the status bar. A rectangle
is a list of X, Y, width and height in CSS pixels."
  (coerce
   (ps-eval :buffer (status-buffer (current-window))
     (flet ((rect (selector)
              (let ((r (ps:chain (nyxt/ps:qs document selector)
                                 (get-bounding-client-rect))))
                (list (ps:@ r left) (ps:@ r top) (ps:@ r width) (ps:@ r height)))))
       (list (rect "#new-buffer")
             (rect ".selected-tab .tab-close")
             (rect ".tab:not(.selected-tab) .tab-close"))))
   'list))

(defparameter *snapshot-script* "
const [rects] = arguments;
const resolve = arguments[arguments.length - 1];
const win = Services.wm.getMostRecentWindow('navigator:browser');
const browser = win.document.querySelector('browser[nyxt-kind=\"status\"]');
const global = browser.browsingContext.currentWindowGlobal;
const canvas = win.document.createElementNS('http://www.w3.org/1999/xhtml', 'canvas');
const context = canvas.getContext('2d');
(async () => {
  const shots = [];
  for (const [x, y, width, height] of rects) {
    const left = Math.floor(x);
    const top = Math.floor(y);
    const rect = new win.DOMRect(left, top, Math.ceil(x + width) - left,
                                 Math.ceil(y + height) - top);
    const bitmap = await global.drawSnapshot(rect, 1, 'rgb(0,0,0)');
    canvas.width = bitmap.width;
    canvas.height = bitmap.height;
    context.drawImage(bitmap, 0, 0);
    const data = context.getImageData(0, 0, bitmap.width, bitmap.height).data;
    const lightness = [];
    for (let i = 0; i < data.length; i += 4) {
      lightness.push(Math.round(0.299 * data[i] + 0.587 * data[i + 1]
                                + 0.114 * data[i + 2]));
    }
    shots.push({ left, top, width: bitmap.width, height: bitmap.height, lightness });
  }
  resolve(shots);
})().catch(error => resolve(String(error)));
")

(defun ink (shot)
  "Return the ink of SHOT as a list of the ink of each pixel, row by row. The
background is the most common lightness of SHOT. The ink of a pixel is its
difference from the background toward the pixel that differs most, scaled to
0..1. Pixels that differ in the other direction, such as the edge of a tab,
have no ink."
  (let* ((lightness (coerce (gethash "lightness" shot) 'list))
         (counts (make-hash-table)))
    (dolist (value lightness)
      (incf (gethash value counts 0)))
    (let* ((background (loop with best = 0 and most = -1
                             for value being the hash-keys of counts using (hash-value count)
                             when (> count most) do (setf best value most count)
                             finally (return best)))
           (farthest (reduce (lambda (a b)
                               (if (> (abs (- b background)) (abs (- a background))) b a))
                             lightness))
           (sign (if (>= farthest background) 1 -1))
           (range (if (plusp sign) (- 255 background) background)))
      (mapcar (lambda (value) (/ (max 0 (* sign (- value background))) (max range 1)))
              lightness))))

(defun ink-center (shot)
  "Return the vertical center of the ink of SHOT in CSS pixels of the status
bar, weighted by ink."
  (let ((width (gethash "width" shot))
        (sum 0) (weighted 0))
    (loop for value in (ink shot)
          for index from 0
          do (incf sum value)
             (incf weighted (* value (+ (floor index width) 1/2))))
    (float (+ (gethash "top" shot) (/ weighted sum)))))

(defun crisp-share (shot)
  "Return the share of the ink of SHOT that is in pixels with an ink of 0.85
or more."
  (let ((ink (ink shot)))
    (float (/ (reduce #'+ (remove-if (lambda (value) (< value 0.85)) ink))
              (reduce #'+ ink)))))

(defun rows (shot)
  "Return the rows of SHOT as strings. A pixel with an ink of 0.85 or more is
#, a pixel with less ink is +, and a pixel without ink is a dot."
  (let ((width (gethash "width" shot)))
    (loop for row on (ink shot) by (lambda (list) (nthcdr width list))
          collect (map 'string (lambda (value)
                                 (cond ((>= value 0.85) #\#)
                                       ((> value 0.1) #\+)
                                       (t #\.)))
                       (subseq row 0 width)))))

(defun run-tab-tests ()
  (check "the pages are loaded"
         (wait-for 60 (lambda ()
                        (and (find "One" (buffer-list) :key #'title :test #'string=)
                             (find "Two" (buffer-list) :key #'title :test #'string=)))))
  (sleep 3)
  (marionette-connect)
  (let* ((rects (element-rects))
         (shots (coerce (chrome-script *snapshot-script*
                                       (format nil "[~a]" (njson:encode rects)))
                        'list)))
    (report "the rectangles of the plus, the selected close and the other close: ~s" rects)
    (loop for name in '("plus" "selected close" "other close")
          for shot in shots
          do (report "~a: center ~,2f, crisp share ~,2f~%~{  ~a~%~}"
                     name (ink-center shot) (crisp-share shot) (rows shot)))
    (mhcu "shot" "/var/tmp/ngtest/tabs.png")
    (destructuring-bind (plus selected other) shots
      (check "the plus is centered with the close button of the selected tab"
             (<= (abs (- (ink-center plus) (ink-center selected))) 0.5))
      (check "the plus is centered with the close button of another tab"
             (<= (abs (- (ink-center plus) (ink-center other))) 0.5))
      (check "the plus is drawn with whole pixels" (>= (crisp-share plus) 0.9)))))

(handler-bind ((error (lambda (condition)
                        (report "ERROR ~a" condition)
                        (sb-debug:print-backtrace :count 30)
                        (uiop:quit 1))))
  (write-pages)
  (mhcu "key" "Shift_L")
  (nyxt:start :urls (list (format nil "file://~aone.html" *pages*)
                          (format nil "file://~atwo.html" *pages*))
              :no-auto-config t)
  (run-tab-tests)
  (report "~a failed checks" *failures*)
  (nyxt:quit)
  (sleep 3)
  (report "done"))
(uiop:quit 0)

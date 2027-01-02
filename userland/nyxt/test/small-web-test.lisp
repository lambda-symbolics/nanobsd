;;;; Check that each start of Nyxt opens Kagi Small Web in a new buffer, as set
;;;; in the configuration. The test starts Nyxt twice, first without a URL and
;;;; then with a URL. It needs the network. Run it with run-small-web-test.sh.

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

(defun wait-for (seconds predicate)
  (loop repeat (* 10 seconds)
        until (ignore-errors (funcall predicate))
        do (sleep 0.1))
  (ignore-errors (funcall predicate)))

(defun page (name)
  (format nil "file:///var/tmp/ngtest/pages/~a.html" name))

(defun small-web-buffers ()
  "Return the buffers whose URL is on Kagi Small Web."
  (remove-if-not (lambda (buffer)
                   (uiop:string-prefix-p "https://kagi.com/smallweb"
                                         (render-url (url buffer))))
                 (buffer-list)))

(defun shown-buffer ()
  (buffer (current-window)))

(defun settled-p ()
  "Return true if no buffer is loading. A new tab reports about:blank as its URL
until its page starts to load, so URLs are only compared after this."
  (notany (lambda (buffer) (member (nyxt::status buffer) '(:loading)))
          (buffer-list)))

(defun post-p (buffer)
  "Return true if Kagi Small Web has redirected BUFFER to a post."
  (search "/smallweb/?url=" (render-url (url buffer))))

(defun first-start ()
  "Start without a URL. Kagi Small Web is shown."
  (nyxt:start :no-auto-config t)
  (wait-for 30 (lambda () (and (settled-p)
                               (post-p (shown-buffer)))))
  (report "the URL of the shown buffer: ~a" (render-url (url (shown-buffer))))
  (check "Kagi Small Web is opened in one new buffer"
         (= 1 (length (small-web-buffers))))
  (check "the Small Web buffer is shown and shows a post" (post-p (shown-buffer)))
  ;; Late events of the Small Web page arrive before the quit. A load event
  ;; after the quit stops the test, because Nyxt runs from the REPL here.
  (sleep 3)
  (nyxt:quit)
  (sleep 3))

(defun second-start ()
  "Start with a URL. The URL is shown and Kagi Small Web is opened behind it."
  (nyxt:start :urls (list (page "a")) :no-auto-config t)
  (wait-for 30 (lambda () (and (settled-p)
                               (= 2 (length (small-web-buffers)))
                               (some #'post-p (small-web-buffers)))))
  (report "shown: ~a, buffers: ~{~a~^, ~}"
          (render-url (url (shown-buffer)))
          (mapcar (lambda (buffer) (render-url (url buffer))) (buffer-list)))
  (check "a second Small Web buffer is opened next to the restored one"
         (= 2 (length (small-web-buffers))))
  (check "the URL given at startup is shown"
         (uiop:string-prefix-p (page "a") (render-url (url (shown-buffer)))))
  (sleep 3)
  (nyxt:quit)
  (sleep 3))

(handler-bind ((error (lambda (condition)
                        (report "ERROR ~a" condition)
                        (sb-debug:print-backtrace :count 30)
                        (uiop:quit 1))))
  (first-start)
  (second-start)
  (report "~a failed checks" *failures*)
  (report "done"))
(uiop:quit 0)

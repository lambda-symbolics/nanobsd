;;;; Check that the rows of prompts fill the height of the prompt. Run it with
;;;; run-prompt-test.sh.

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


(defvar *gap-js* "(() => {
  const rows = [...document.querySelectorAll('.source-content tr')];
  const last = rows.length ? rows[rows.length - 1].getBoundingClientRect().bottom : 0;
  const box = q => { const e = document.querySelector(q);
    if (!e) return null; const r = e.getBoundingClientRect();
    return [Math.round(r.top * 10) / 10, Math.round(r.height * 10) / 10]; };
  return JSON.stringify({rows: rows.length, lastBottom: Math.round(last),
                         height: window.innerHeight,
                         area: box('#prompt-area'), suggestions: box('#suggestions'),
                         source: box('.source'), name: box('.source-name'),
                         table: box('.source-content'), th: box('.source-content th'),
                         td: box('.source-content td')});
})()")

(defun gap (name)
  (let ((prompt (first (nyxt::active-prompt-buffers (current-window)))))
    (report "~a: window ~a, ffi-height ~a, rows ~a, layout ~a" name
            (and prompt (nyxt::prompt-suggestion-window prompt (nyxt::current-source prompt)))
            (and prompt (ffi-height prompt))
            (and prompt (length (prompter:suggestions (nyxt::current-source prompt))))
            (and prompt (ffi-buffer-evaluate-javascript prompt *gap-js*)))))

(defun run-prompt-tests ()
  (report "loaded example.com: ~a" (wait-for 30 (lambda () (search "example.com" (page-url)))))
  (sleep 2)
  (mhcu "key" "ctrl+space")
  (wait-for 10 (lambda () (nyxt::active-prompt-buffers (current-window))))
  (sleep 3)
  (gap "execute-command")
  (shot "prompt1")
  (dotimes (i 12) (mhcu "key" "Down"))
  (sleep 1)
  (gap "execute-command after 12 downs")
  (shot "prompt2")
  (mhcu "key" "Escape")
  (sleep 1)
  (mhcu "key" "ctrl+l")
  (wait-for 10 (lambda () (nyxt::active-prompt-buffers (current-window))))
  (sleep 3)
  (gap "set-url")
  (shot "prompt3")
  (report "default search engine: ~a" (nyxt::name (nyxt::default-search-engine *browser*)))
  (mhcu "type" "common lisp")
  (sleep 4)
  (let* ((prompt (first (nyxt::active-prompt-buffers (current-window))))
         (source (and prompt (find 'nyxt::url-or-query-source
                                   (prompter:sources prompt) :key #'type-of))))
    (report "search suggestions: ~a"
            (and source (mapcar (lambda (suggestion)
                                  (render-url (url (prompter:value suggestion))))
                                (prompter:suggestions source)))))
  (shot "prompt4")
  (mhcu "key" "Escape")
  (sleep 1))

(handler-bind ((error (lambda (condition)
                        (report "ERROR ~a" condition)
                        (sb-debug:print-backtrace :count 30)
                        (uiop:quit 1))))
  (mhcu "key" "Shift_L")
  (nyxt:start :urls (quote ("https://example.com/")) :no-auto-config t)
  (run-prompt-tests)
  (report "quitting")
  (nyxt:quit)
  (sleep 3)
  (report "done"))
(uiop:quit 0)

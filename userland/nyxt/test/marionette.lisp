;;;; A client of Marionette, the remote protocol of Firefox, for the tests of
;;;; Nyxt. Load it after Nyxt. Firefox enables Marionette on port 2828 if the
;;;; variable MOZ_MARIONETTE is set. Scripts in the chrome context also need
;;;; MOZ_REMOTE_ALLOW_SYSTEM_ACCESS.

(require "sb-bsd-sockets")

(in-package :nyxt-user)

;;; A message is its length in bytes, a colon and the JSON text.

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

(defun chrome-script (script &optional (arguments "[]"))
  "Run SCRIPT in the chrome context with ARGUMENTS, a JSON array. SCRIPT calls
the function in its last argument with the result."
  (gethash "value"
           (marionette "WebDriver:ExecuteAsyncScript"
                       (format nil "{\"script\":~a,\"args\":~a}"
                               (njson:encode script) arguments))))

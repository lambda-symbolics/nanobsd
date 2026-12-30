;;;; Park three threads in SBCL's blocking waits (mutex, condition variable,
;;;; semaphore) for 25 s, so the caller can count the process's wakeups,
;;;; then release them and report how fast each one woke.
(defun now () (/ (get-internal-real-time) internal-time-units-per-second))
(let* ((m (sb-thread:make-mutex :name "held"))
       (m2 (sb-thread:make-mutex :name "cv lock"))
       (q (sb-thread:make-waitqueue))
       (sem (sb-thread:make-semaphore))
       (threads
         (progn
           (sb-thread:grab-mutex m)
           (list (sb-thread:make-thread
                  (lambda () (sb-thread:grab-mutex m) (sb-thread:release-mutex m) (now))
                  :name "mutex")
                 (sb-thread:make-thread
                  (lambda () (sb-thread:with-mutex (m2) (sb-thread:condition-wait q m2)) (now))
                  :name "condvar")
                 (sb-thread:make-thread
                  (lambda () (sb-thread:wait-on-semaphore sem) (now))
                  :name "semaphore")))))
  (format t "~a pid ~d: three threads waiting~%" (lisp-implementation-version) (sb-unix:unix-getpid))
  (finish-output)
  (sleep 25)
  (let ((t0 (now)))
    (sb-thread:release-mutex m)
    (sb-thread:with-mutex (m2) (sb-thread:condition-broadcast q))
    (sb-thread:signal-semaphore sem)
    (dolist (th threads)
      (format t "  ~a woke after ~,1f ms~%" (sb-thread:thread-name th)
              (* 1000 (- (sb-thread:join-thread th) t0))))))

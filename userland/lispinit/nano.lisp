(in-package #:lispinit)

;; If rc started brightnessd, leave the existing FIFO alone.
(unless (probe-file "/var/run/brightnessd.pid")
  (service "brightnessd" '("/usr/local/sbin/brightnessd")))

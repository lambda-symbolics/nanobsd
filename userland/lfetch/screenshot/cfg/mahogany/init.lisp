;;;; A headless Mahogany for the lfetch screenshot: one 2400x1500 output at scale 2.
(in-package #:mahogany)
(define-output-config "shot" "HEADLESS-1" (:mode 2400 1500 :custom t) (:scale 2))
;; One window fills the width of the output.
(setf tree::*strip-default-width* 1)

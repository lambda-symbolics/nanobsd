;;;; lfetch for the screenshot: the defaults without the network line.
(setf *herald* (remove :network *herald*))

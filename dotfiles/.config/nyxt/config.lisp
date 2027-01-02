;;;; The configuration of Nyxt on LispBSD.

(in-package #:nyxt-user)

;;; The theme has a black background, white text and green accents. The green
;;; is the green of the Common Lisp logo. The URL field is black on white. The
;;; font is the font of Alacritty. The status and prompt buffers use 60% of the
;;; default spacing.

(defvar *lispbsd-theme*
  (make-instance 'theme:theme
                 :background-color- "#000000"
                 :background-color "#000000"
                 :background-color+ "#000000"
                 :on-background-color "#FFFFFF"
                 :surface-color "#000000"
                 :url-field-color "#FFFFFF"
                 :on-url-field-color "#000000"
                 :primary-color- "#3FB68B"
                 :primary-color "#3FB68B"
                 :primary-color+ "#3FB68B"
                 :on-primary-color "#000000"
                 :secondary-color- "#3FB68B"
                 :secondary-color "#3FB68B"
                 :secondary-color+ "#3FB68B"
                 :on-secondary-color "#000000"
                 :action-color- "#3FB68B"
                 :action-color "#3FB68B"
                 :action-color+ "#3FB68B"
                 :on-action-color "#000000"
                 :highlight-color- "#3FB68B"
                 :highlight-color "#3FB68B"
                 :highlight-color+ "#3FB68B"
                 :on-highlight-color "#000000"
                 :success-color- "#3FB68B"
                 :success-color "#3FB68B"
                 :success-color+ "#3FB68B"
                 :on-success-color "#000000"
                 :warning-color- "#D2232E"
                 :warning-color "#D2232E"
                 :warning-color+ "#D2232E"
                 :on-warning-color "#FFFFFF"
                 :heading-color "#3FB68B"
                 :logo-color "#3FB68B"
                 :on-logo-color "#000000"
                 :button-color "#000000"
                 :button-color- "#000000"
                 :font-family "ProFontExtended"
                 :monospace-font-family "ProFontExtended"
                 :ui-font-size "9pt"
                 :small-font-size "9pt"
                 :body-font-size "9pt"
                 :heading-font-size "9pt"
                 :title-font-size "9pt"
                 :rounded-corners-p nil
                 :ui-spacing-scale 0.6)
  "The theme of Nyxt on LispBSD.")

;;; Each start of Nyxt opens Kagi Small Web in a new buffer, in addition to the
;;; buffers of the last session. Kagi Small Web shows a random post of a
;;; personal website.

(defvar *small-web-url* "https://kagi.com/smallweb"
  "The URL of Kagi Small Web, or NIL. Each request of the URL is redirected to a
random post. If the value is NIL, no buffer is opened.")

(defun open-small-web (browser)
  "Open `*small-web-url*' in a new buffer if it is not NIL. The buffer is shown
if Nyxt was started without URLs. BROWSER is not used."
  (declare (ignore browser))
  (when *small-web-url*
    (let ((buffer (make-buffer :url (url *small-web-url*))))
      (unless (getf *options* :urls)
        (set-current-buffer buffer)))))

(define-configuration browser
  ((theme *lispbsd-theme*)
   ;; The first search engine is the default.
   (search-engines (list (make-instance 'kagi-search-engine)
                         (make-instance 'ddg-search-engine)
                         (make-instance 'wikipedia-search-engine)))
   (after-startup-hook (hooks:add-hook %slot-value% 'open-small-web))))

;;; The status bar does not show the buttons that go back, go forward, reload
;;; and execute a command. The URL field takes a third of the width.

(define-configuration status-buffer
  ((show-buttons-p nil)
   (url-width 1/3)))

;;; Prompts are as high as 12 suggestion rows.

(define-configuration prompt-buffer
  ((height '(:rows 12))))

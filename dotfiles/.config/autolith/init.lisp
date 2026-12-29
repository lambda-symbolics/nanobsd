;;;; The init file of Autolith on LISPBSD.

;;; The MCP server of Nyxt (the "nyxt" server in mcp.sexp) accepts only
;;; requests that carry the bearer token stored by Nyxt in
;;; ~/.local/share/nyxt/mcp-token.  mcp.sexp takes the Authorization header
;;; from the environment variable NYXT_MCP_AUTHORIZATION, which is set here.
(let ((file (uiop:xdg-data-home "nyxt/mcp-token")))
  (when (uiop:file-exists-p file)
    (setf (uiop:getenv "NYXT_MCP_AUTHORIZATION")
          (format nil "Bearer ~a"
                  (string-trim '(#\Space #\Tab #\Return #\Newline)
                               (uiop:read-file-string file))))))

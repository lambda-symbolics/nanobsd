#!/bin/sh
# Build Nyxt with the Gecko renderer and install it.
# Run as root on the laptop from this directory.
#
# The source is the gecko branch of lambda-symbolics/nyxt in /root/common-lisp/nyxt.
# The dependencies are loaded from the ocicl directory of that tree.
# The script installs these files:
#   /usr/local/lib/nyxt/nyxt               the executable
#   /usr/local/lib/nyxt/libcl-clipboard.so the clipboard library
#   /usr/local/bin/nyxt                    the launcher
#   /usr/local/lib/nyxt-gecko/             the Firefox that Nyxt drives
set -e
here=$(cd "$(dirname "$0")" && pwd)
SBCL=${SBCL:-/usr/local/bin/sbcl}
NYXT=${NYXT:-/root/common-lisp/nyxt}
LIB=${LIB:-/usr/local/lib/nyxt}
OCICL_RUNTIME=${OCICL_RUNTIME:-/root/.local/share/ocicl/ocicl-runtime.lisp}

export PATH=/usr/local/bin:/usr/pkg/bin:/usr/bin:/bin:/usr/sbin:/sbin
export NASDF_USE_LOGICAL_PATHS=true
export LD_LIBRARY_PATH=/usr/pkg/lib:/usr/local/lib
export LIBRARY_PATH=/usr/pkg/lib
export C_INCLUDE_PATH=/usr/pkg/include:/usr/X11R7/include
# Without this setting, ASDF loads older copies of some dependencies from
# ~/common-lisp.
export CL_SOURCE_REGISTRY="(:source-registry :ignore-inherited-configuration)"
# cl-clipboard has a GNU makefile.
export MAKE="$here/clipmake"

cd "$NYXT"
rm -f "$NYXT/nyxt"
"$SBCL" --dynamic-space-size 4096 --no-userinit --non-interactive \
  --eval '(require "asdf")' \
  --eval "(load \"$OCICL_RUNTIME\")" \
  --eval '(setf ocicl-runtime:*download* nil)' \
  --eval "(push (lambda (name) (let ((name (asdf:coerce-name name))) (when (or (string= name \"nyxt\") (uiop:string-prefix-p \"nyxt/\" name)) (pathname \"$NYXT/nyxt.asd\")))) asdf:*system-definition-search-functions*)" \
  --eval "(asdf:load-asd \"$NYXT/libraries/nasdf/nasdf.asd\")" \
  --eval "(asdf:load-asd \"$NYXT/nyxt.asd\")" \
  --eval '(asdf:load-system :nyxt/gecko-application)' \
  --eval '(nyxt:prepare-relocatable-libraries)' \
  --eval '(asdf:make :nyxt/gecko-application)' \
  --eval '(uiop:quit 0 nil)'

mkdir -p "$LIB"
install -m 755 "$NYXT/nyxt" "$LIB/nyxt.new"
mv "$LIB/nyxt.new" "$LIB/nyxt"
install -m 755 "$NYXT"/ocicl/cl-clipboard-*/libcl-clipboard.so "$LIB/libcl-clipboard.so"
install -m 755 "$here/nyxt" /usr/local/bin/nyxt
sh "$NYXT/source/renderer/gecko/install.sh"
ls -l "$LIB" /usr/local/bin/nyxt

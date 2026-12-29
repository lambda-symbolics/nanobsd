#!/bin/sh
# Usage: yt-filter-check.sh POLICIES.json DUMP.html
#
# Count the elements of a rendered YouTube page that are matched by the uBlock
# rules in POLICIES.json (the Nyxt policy file).  DUMP.html is a page written
# by yt-dump.mjs.  The scripts of the page are removed, the page is loaded
# again in headless Chromium, and each rule without a uBlock procedural
# operator is run as a CSS selector.  The output contains the count of each
# rule, the count of normal videos inside hidden elements and the count of
# Shorts links that are not hidden.
policies=$1
in=$2
out=${in%.html}.static.html
profile=$(mktemp -d)
trap 'rm -rf "$profile"' EXIT

sels=$(node -e '
const j = require(require("path").resolve(process.argv[1]));
const f = j.policies["3rdparty"].Extensions["uBlock0@raymondhill.net"].toOverwrite.filters;
for (const l of f)
  if (l.startsWith("www.youtube.com##") && !l.includes(":has-text"))
    process.stdout.write(JSON.stringify(l.slice("www.youtube.com##".length)) + ",");
' "$policies")

perl -0pe 's/<script\b.*?<\/script>//gis; s/<link\b[^>]*>//gis' "$in" > "$out"
cat >> "$out" <<EOS
<pre id="ytcheck"></pre>
<script>
var sels = [$sels];
var normalSel = 'a[href^="/watch?v="]#thumbnail, a[href^="/watch?v="].yt-lockup-view-model__content-image';
var r = [];
var hidden = new Set();
function isHidden(e) {
  for (; e; e = e.parentElement)
    if (hidden.has(e)) return true;
  return false;
}
sels.forEach(function (s) {
  var n = document.querySelectorAll(s);
  n.forEach(function (e) { hidden.add(e); });
  r.push(n.length + "\t" + s);
});
var normal = Array.from(document.querySelectorAll(normalSel));
r.push("normal videos hidden: " + normal.filter(isHidden).length + " of " + normal.length);
r.push("shorts links left visible: " + Array.from(document.querySelectorAll('a[href^="/shorts/"]')).filter(function (a) { return !isHidden(a); }).length);
document.getElementById("ytcheck").textContent = r.join("\n");
</script>
EOS
timeout 60 chromium --headless=new --no-sandbox --disable-gpu \
    --user-data-dir="$profile" --dump-dom "file://$(realpath "$out")" 2>/dev/null |
    sed -n '/<pre id="ytcheck">/,/<\/pre>/p' |
    sed 's/<[^>]*>//g; s/&gt;/>/g; s/&quot;/"/g'

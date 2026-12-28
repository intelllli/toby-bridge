#!/usr/bin/env bash
# Usage : bash docs/build-guide.sh github.com/compte/toby-bridge
set -e; cd "$(dirname "$0")"; REPO=${1:-github.com/intelllli/toby-bridge}
sed "s#__REPO__#$REPO#g" guide.html > .guide.html
"${CHROME:-google-chrome}" --headless --no-sandbox --allow-file-access-from-files --no-pdf-header-footer --print-to-pdf=Guide-Toby-Bridge.pdf "file://$PWD/.guide.html" >/dev/null 2>&1; rm .guide.html

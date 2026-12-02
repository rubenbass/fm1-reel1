#!/bin/sh
# REEL-1 phone mode: the test page as one file (engine.wasm as base64, worklet.js as text, the fonts as data: URLs)
# -> phone/poc/build/phone.html
# A host that serves only the page itself (the published artifact, on phones: engine.wasm 403) needs it this way.
set -e
cd "$(dirname "$0")/poc"
mkdir -p build
python3 - <<'PY'
import base64, json
s = open('index.html').read()
inj = '<script>window.ENGINE_B64=%s;window.WORKLET_SRC=%s;</script>\n<script>\nconst SR' % (
    json.dumps(base64.b64encode(open('engine.wasm', 'rb').read()).decode()), json.dumps(open('worklet.js').read()))
assert s.count('<script>\nconst SR') == 1
s = s.replace('<script>\nconst SR', inj)
# the fonts inside (fonts/fonts.css, its woff2 files as data: URLs): the page loads nothing from anywhere else
css = open('fonts/fonts.css').read()
for f in ('Archivo.woff2', 'JetBrainsMono.woff2'):
    css = css.replace('url(%s)' % f, 'url(data:font/woff2;base64,%s)' % base64.b64encode(open('fonts/' + f, 'rb').read()).decode())
assert s.count('<link rel="stylesheet" href="fonts/fonts.css">') == 1
s = s.replace('<link rel="stylesheet" href="fonts/fonts.css">', '<style>\n' + css + '</style>')
open('build/phone.html', 'w').write(s)
PY
ls -la build/phone.html

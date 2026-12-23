#!/usr/bin/env python3
"""A fake box for the phone page (STATUS 135), to test on the PC.

Serves the real page (www/) and runs the REAL handlers (libexec/notatv/phone/set, state, logs, lang) with their
paths moved into a sandbox directory, the way phone-agent runs them on the box (the httpd/phone-cgi/phone-agent hop
itself is not run). What set writes goes to /tmp/notatv-inbox, where a tvshell on the PC reads it; state reads
<sandbox>/run/phone-state.json, which tvshell writes when started with TVSHELL_PHONE_DIR=<sandbox>/run.

  python3 scripts/mocks/phone-mock.py [--port 8099] [--dir /tmp/phone-mock] [--pin 123456]

Prints the address with the QR key (#k=...) and the code. Start tvshell next to it, e.g.:
  TVSHELL_PHONE_DIR=/tmp/phone-mock/run scripts/uitest.sh /tmp/out "w:100;o:keyboard;w:5000000"
"""
import argparse
import http.server
import os
import shutil
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
OVL = os.path.join(ROOT, 'external/board/notatv/rootfs-overlay')
WWW = os.path.join(OVL, 'usr/share/notatv/www')
LIBEXEC = os.path.join(OVL, 'usr/libexec/notatv')
PO = os.path.join(ROOT, 'src/shell/assets/lang')
PHONEBOX = os.path.join(ROOT, 'src/shell/phonebox')


def sandbox(d, pin):
    """the handlers with their box paths moved into d"""
    lib, run, data, binp = (os.path.join(d, x) for x in ('libexec', 'run', 'data', 'bin'))
    for x in (lib, os.path.join(lib, 'phone'), run, data, binp):
        os.makedirs(x, exist_ok=True)
    subs = [('/usr/libexec/notatv', lib), ('/run/notatv', run), ('/data/notatv', data)]

    def copy(src, dst):
        s = open(src, encoding='utf-8').read()
        for a, b in subs:
            s = s.replace(a, b)
        s = s.replace('H=/usr/libexec/notatv', 'H=' + lib)
        open(dst, 'w', encoding='utf-8').write(s)
        os.chmod(dst, 0o755)

    copy(os.path.join(LIBEXEC, 'cgi.sh'), os.path.join(lib, 'cgi.sh'))
    for ep in ('set', 'state', 'art', 'logs', 'lang'):
        copy(os.path.join(LIBEXEC, 'phone', ep), os.path.join(lib, 'phone', ep))
    shutil.copy(PHONEBOX, os.path.join(lib, 'phonebox'))
    # helpers the handlers call: power/cec/logs only say what they would do
    for name in ('power', 'cec'):
        p = os.path.join(lib, name)
        open(p, 'w').write('#!/bin/sh\necho "mock: %s $*" >&2\n' % name)
        os.chmod(p, 0o755)
    p = os.path.join(lib, 'logs')
    open(p, 'w').write('#!/bin/sh\necho "mock logs" | gzip\n')
    os.chmod(p, 0o755)
    # busybox's usleep
    p = os.path.join(binp, 'usleep')
    open(p, 'w').write('#!/bin/sh\nexec sleep "$(awk "BEGIN{print $1/1000000}")"\n')
    os.chmod(p, 0o755)
    conf = os.path.join(data, 'notatv.conf')
    if not os.path.exists(conf):
        open(conf, 'w').write('phone_pin=%s\nlanguage=da\n' % pin)
    key = subprocess.run([PHONEBOX, 'newkey', os.path.join(data, 'phone-key')], capture_output=True, text=True,
                         check=True).stdout.strip()
    return lib, binp, key


class H(http.server.SimpleHTTPRequestHandler):
    lib = binp = None

    def __init__(self, *a, **k):
        super().__init__(*a, directory=WWW, **k)

    def log_message(self, fmt, *args):
        sys.stderr.write('%s\n' % (fmt % args))

    def do_GET(self):
        if self.path.startswith('/lang/') and self.path.endswith('.po'):
            f = os.path.join(PO, os.path.basename(self.path))
            if os.path.isfile(f):
                b = open(f, 'rb').read()
                self.send_response(200)
                self.send_header('Content-Type', 'text/plain; charset=utf-8')
                self.send_header('Content-Length', str(len(b)))
                self.end_headers()
                self.wfile.write(b)
                return
        if self.path.startswith('/art/') and self.path.endswith('.jpg'):
            f = os.path.join(ROOT, 'src/shell/assets/home', os.path.basename(self.path))
            if os.path.isfile(f):
                b = open(f, 'rb').read()
                self.send_response(200)
                self.send_header('Content-Type', 'image/jpeg')
                self.send_header('Content-Length', str(len(b)))
                self.end_headers()
                self.wfile.write(b)
                return
        if self.path.startswith('/cgi-bin/'):
            return self.cgi(b'')
        return super().do_GET()

    def do_POST(self):
        n = int(self.headers.get('Content-Length') or 0)
        self.cgi(self.rfile.read(n) if n else b'')

    def cgi(self, body):
        ep = self.path.split('/cgi-bin/', 1)[1].split('?')[0]
        if ep not in ('set', 'state', 'art', 'logs', 'lang'):
            self.send_error(404)
            return
        env = dict(os.environ, REQUEST_METHOD=self.command, CONTENT_LENGTH=str(len(body)),
                   REMOTE_ADDR=self.client_address[0], PATH=self.binp + ':' + os.environ.get('PATH', ''))
        r = subprocess.run([os.path.join(self.lib, 'phone', ep)], input=body, capture_output=True, env=env)
        if r.stderr:
            sys.stderr.write(r.stderr.decode(errors='replace'))
        out = r.stdout
        head, _, rest = out.partition(b'\r\n\r\n')
        status, hdrs = 200, []
        for line in head.split(b'\r\n'):
            k, _, val = line.decode(errors='replace').partition(':')
            if k.lower() == 'status':
                status = int(val.strip().split()[0])
            elif k:
                hdrs.append((k, val.strip()))
        self.send_response(status)
        for k, val in hdrs:
            self.send_header(k, val)
        self.send_header('Content-Length', str(len(rest)))
        self.end_headers()
        self.wfile.write(rest)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--port', type=int, default=8099)
    ap.add_argument('--dir', default='/tmp/phone-mock')
    ap.add_argument('--pin', default='123456')
    a = ap.parse_args()
    if not os.path.exists(PHONEBOX):
        sys.exit('build src/shell/phonebox first (make -C src/shell phonebox)')
    H.lib, H.binp, key = sandbox(a.dir, a.pin)
    os.makedirs('/tmp/notatv-inbox', exist_ok=True)
    print('phone page: http://localhost:%d/#k=%s   code: %s' % (a.port, key, a.pin), flush=True)
    print('tvshell: TVSHELL_PHONE_DIR=%s/run' % a.dir, flush=True)
    http.server.ThreadingHTTPServer(('127.0.0.1', a.port), H).serve_forever()


if __name__ == '__main__':
    main()

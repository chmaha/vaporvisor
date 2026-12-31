#!/usr/bin/env python3
"""download_check.py <VaporVisorDev> <Vapor480.irpack> <Vapor960.irpack> <work folder>: the set list against a local server."""
import hashlib, http.server, json, os, re, subprocess, sys, threading, time

dev, p480, p960, work = [os.path.abspath(p) for p in sys.argv[1:5]]
SPEED = 150_000_000
ranges, asked7 = {}, []
listed = json.load(open(os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'resources', 'sets', 'sets.json')))
for s in listed['sets']:
    if s['id'] in ('vapor480', 'vapor960'):
        pack = p480 if s['id'] == 'vapor480' else p960
        s['bytes'], s['sha256'] = os.path.getsize(pack), hashlib.file_digest(open(pack, 'rb'), 'sha256').hexdigest()
listed['sets'].append({**listed['sets'][0], 'id': 'vaporlater', 'name': 'VaporLater', 'needs': '99.0'})
LISTS = {'/sets.json': json.dumps(listed), '/sets.json.page': '<html>hello</html>', '/sets.json.newer': json.dumps({**listed, 'format': 2}), '/sets.json.huge': json.dumps(listed) + ' ' * 400000}


class Handler(http.server.BaseHTTPRequestHandler):
    def do_GET(self):
        name = self.path.split('/')[-1]
        if self.path.startswith('/sets.json'):
            if self.path.endswith('.slow'): time.sleep(8)
            body = LISTS.get(self.path, '').encode()
            self.send_response(200 if body else 404); self.send_header('Content-Length', str(len(body))); self.end_headers()
            try: self.wfile.write(body)
            except OSError: pass
            return
        if self.path.startswith('/moved'):
            self.serve(p480 if '480' in name else p960, name); return
        if 'Places' in name: self.send_error(404); return
        if name == 'Vapor7.irpack':
            asked7.append(1)
            if len(asked7) > 1: self.send_error(404)
            else: self.serve(p480, name, 5_000_000)
            return
        self.send_response(302); self.send_header('Location', '/moved/' + name); self.send_header('Content-Length', '0'); self.end_headers()

    def serve(self, path, name, size=None):
        size = size or os.path.getsize(path)
        want = re.match(r'bytes=(\d+)-', self.headers.get('Range', ''))
        at = int(want[1]) if want else 0
        first = name not in ranges
        ranges.setdefault(name, []).append(at)
        self.send_response(206 if want else 200)
        self.send_header('Content-Length', str(size - at))
        if want: self.send_header('Content-Range', f'bytes {at}-{size - 1}/{size}')
        self.end_headers()
        end = 200_000_000 if '960' in name and first else size
        with open(path, 'rb') as f:
            f.seek(at)
            try:
                while at < end:
                    b = f.read(min(1 << 20, end - at)); self.wfile.write(b); at += len(b); time.sleep(len(b) / SPEED)
            except (BrokenPipeError, ConnectionResetError):
                pass
        self.close_connection = True

    def log_message(self, *a): print("server", round(time.time() % 1000, 2), a[1] if len(a) > 1 else a, flush=True) if os.environ.get("SHOW") else None


server = http.server.ThreadingHTTPServer(('127.0.0.1', 0), Handler)
threading.Thread(target=server.serve_forever, daemon=True).start()
os.makedirs(work, exist_ok=True)
opened = work + "/opened.txt"
os.makedirs(work + "/bin", exist_ok=True)
with open(work + "/bin/xdg-open", "w") as f: f.write(f"#!/bin/sh\nprintf %s \"$1\" > \"{opened}\"\n")
os.chmod(work + "/bin/xdg-open", 0o755)
env = {**os.environ, "PATH": work + "/bin:" + os.environ["PATH"], 'HOME': work, 'XDG_DATA_HOME': work + '/share', 'XDG_CONFIG_HOME': work + '/config', 'VAPORVISOR_SETS_URL': f'http://127.0.0.1:{server.server_port}/', 'VAPORVISOR_LIST_URL': f'http://127.0.0.1:{server.server_port}/sets.json'}
c = subprocess.run([dev, 'catalog', '--work', work], env=env, cwd=work, timeout=120)
r = subprocess.run([dev, 'download', '--out', work + '/pictures'], env=env, cwd=work, timeout=280)
print('asked for', ranges)
folder = open(opened).read() if os.path.exists(opened) else ""
print("opened", folder)
bad = c.returncode != 0 or r.returncode != 0 or folder.rstrip("/") != work + "/share/VaporVisor" or len(ranges['Vapor960.irpack']) < 2 or not all(v[-1] > 0 for k, v in ranges.items() if k != 'Vapor7.irpack')
print('FAILED' if bad else 'all passed')
sys.exit(bad)

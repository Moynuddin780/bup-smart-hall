import json, re, urllib.error, urllib.parse, urllib.request, http.cookiejar, uuid
PY, CPP = 'http://127.0.0.1:5401', 'http://127.0.0.1:5402'

class NoRedirect(urllib.request.HTTPRedirectHandler):
    def redirect_request(self, *a, **k): return None

class Client:
    def __init__(self, base):
        self.base, self.jar = base, http.cookiejar.CookieJar()
        self.op = urllib.request.build_opener(urllib.request.HTTPCookieProcessor(self.jar), NoRedirect)
        self.token = ''
    def req(self, path, data=None, js=None, headers=None, files=None):
        h = dict(headers or {})
        body = None
        if files is not None:
            bnd = 'B' + uuid.uuid4().hex
            parts = []
            d = dict(data or {}); d.setdefault('csrf_token', self.token)
            for k, v in d.items():
                for x in (v if isinstance(v, list) else [v]):
                    parts.append(('--%s\r\nContent-Disposition: form-data; name="%s"\r\n\r\n%s\r\n' % (bnd, k, x)).encode())
            for k, (fn, content) in files.items():
                parts.append(('--%s\r\nContent-Disposition: form-data; name="%s"; filename="%s"\r\nContent-Type: image/jpeg\r\n\r\n' % (bnd, k, fn)).encode() + content + b'\r\n')
            body = b''.join(parts) + ('--%s--\r\n' % bnd).encode()
            h['Content-Type'] = 'multipart/form-data; boundary=' + bnd
        elif js is not None:
            body = json.dumps(js).encode(); h['Content-Type'] = 'application/json'; h['X-CSRFToken'] = self.token
        elif data is not None:
            d = dict(data); d.setdefault('csrf_token', self.token); body = urllib.parse.urlencode(d, doseq=True).encode()
        r = urllib.request.Request(self.base + path, data=body, headers=h)
        try:
            resp = self.op.open(r, timeout=60)
            status, hdrs, out = resp.status, resp.headers, resp.read()
        except urllib.error.HTTPError as e:
            status, hdrs, out = e.code, e.headers, e.read()
        text = out.decode('utf-8', 'replace')
        m = re.search(r'name="csrf-token" content="([^"]+)"', text) or re.search(r'name="csrf_token" value="([^"]+)"', text)
        if m: self.token = m.group(1)
        return status, hdrs, text
    def login(self, u, p):
        self.req('/login')
        return self.req('/login', {'username': u, 'password': p})

def drop_div(text, start_tag):
    """Remove every <div> that starts with start_tag, including its nested divs."""
    while (i := text.find(start_tag)) >= 0:
        depth, j = 0, i
        for m in re.finditer(r'<div\b|</div>', text[i:]):
            depth += 1 if m.group(0) == '<div' else -1
            if depth == 0:
                j = i + m.end()
                break
        text = text[:i] + text[j:]
    return text


def norm(text):
    text = re.sub(r'(name="csrf-token" content=")[^"]+', r'\1X', text)
    text = re.sub(r'(name="csrf_token" value=")[^"]+', r'\1X', text)
    # added after the rewrite (the legacy app only stubs them): food routine card and today's menu lines
    text = drop_div(text, '<div class="card-x mt-4 routine-card">')
    text = re.sub(r'<div class="menu-line[^"]*">.*?</div>', '', text, flags=re.S)
    text = re.sub(r'\s*<a href="/routine/\w+"[^>]*><i class="fa fa-calendar-week"></i> Food Routine</a>', '', text)
    return text

"""
Live camera pipeline — gate entry/exit and dining-hall cameras.

    camera URL ──► ffmpeg (RTSP over TCP, scaled to ≤1280 px) ──► grabber thread
                    keeps only the NEWEST frame, so recognition never falls behind
                                        │
                  recognition thread: detect → identify → confirm (2 sightings)
                                        │
                  on_event() writes to the database immediately
                  (gate: movement log · dining: visit + meal ON/OFF check)

A blank URL means the server's local webcam. A session reconnects by itself when a
stream drops; "Always on" cameras are (re)started by the supervisor in pipelines.py.
"""
import atexit
import os
import re
import shutil
import subprocess
import threading
import time
import traceback
from collections import deque
from datetime import datetime
from urllib.parse import urlsplit, urlunsplit

os.environ.setdefault('OPENCV_FFMPEG_CAPTURE_OPTIONS', 'rtsp_transport;tcp|max_delay;500000')

import numpy as np  # noqa: E402

from app.services import face  # noqa: E402

cv2 = face.cv2
FFMPEG_BIN = shutil.which('ffmpeg')
FFPROBE_BIN = shutil.which('ffprobe')

MAX_WIDTH = int(os.environ.get('CAMERA_MAX_WIDTH', 1280))     # frames are scaled down to this
MAX_INFER_FPS = float(os.environ.get('CAMERA_MAX_FPS', 8))    # recognition passes per second per camera
CONFIRM_HITS = 2          # a student must be recognised this many times …
CONFIRM_WINDOW = 4.0      # … within this many seconds before anything is recorded
STALL_SECONDS = 12        # no new frame for this long → restart the stream


def _ffmpeg_version():
    if not FFMPEG_BIN:
        return None
    try:
        out = subprocess.run([FFMPEG_BIN, '-hide_banner', '-version'],
                             capture_output=True, text=True, timeout=5).stdout
        m = re.search(r'version\s+n?(\d+)\.(\d+)', out)
        return (int(m.group(1)), int(m.group(2))) if m else (99, 0)   # git builds are recent
    except Exception:
        return (99, 0)


FFMPEG_VERSION = _ffmpeg_version()


# ─────────────────────────── helpers ───────────────────────────
def is_network(url):
    return bool(re.match(r'^(rtsps?|rtmp|https?|udp|tcp|srt)://', url or '', re.I))


def mask_url(url):
    """Hide the camera password before showing a URL on screen."""
    if not url:
        return 'Local webcam (index 0)'
    try:
        p = urlsplit(url)
        if p.password:
            host = f'{p.hostname}:{p.port}' if p.port else p.hostname
            return urlunsplit((p.scheme, f'{p.username}:•••@{host}', p.path, p.query, p.fragment))
    except ValueError:
        pass
    return url


def explain(stderr_text):
    """Turn ffmpeg/ffprobe errors into advice an admin can act on."""
    t = (stderr_text or '').lower()
    rules = [
        (('401', 'unauthorized'), 'Wrong camera username or password (401 Unauthorized).'),
        (('404', 'not found'), 'Stream path not found on the camera (404) — check the part of the URL after the IP:port.'),
        (('connection refused',), 'Camera refused the connection — check the IP address and RTSP port (usually 554).'),
        (('no route to host', 'network is unreachable'), 'Camera is unreachable from this server — check the network / IP address.'),
        (('name or service not known', 'failed to resolve', 'temporary failure in name resolution'), 'Unknown camera host name.'),
        (('timed out', 'timeout', 'operation not permitted'), 'No response from the camera — is it powered on and on the same network?'),
        (('vps 0 does not exist', 'pps id', 'sps id'), 'H.265 stream could not be decoded — set the camera to H.264 or use the sub-stream (subtype=1).'),
        (('invalid data found',), 'The camera sent data that could not be decoded — check the stream URL and codec.'),
    ]
    for keys, msg in rules:
        if any(k in t for k in keys):
            return msg
    lines = [l.strip() for l in (stderr_text or '').splitlines() if l.strip()]
    return lines[-1][:220] if lines else 'Could not open the stream.'


class FFmpegStream:
    """Raw BGR frames from the ffmpeg CLI — robust for RTSP (TCP) and H.265 cameras."""

    def __init__(self, url, max_width=MAX_WIDTH):
        self.url, self.proc = url, None
        self.w = self.h = self.src_w = self.src_h = 0
        self.codec, self.error = '', None
        self._err = deque(maxlen=12)
        self._open(max_width)

    def _input_opts(self, for_probe=False):
        low = self.url.lower()
        opts = []
        if low.startswith(('rtsp://', 'rtsps://')):
            # ffmpeg ≥5 renamed -stimeout to -timeout (in 4.x "-timeout" would mean *listen* mode)
            opts += ['-rtsp_transport', 'tcp',
                     '-timeout' if FFMPEG_VERSION >= (5, 0) else '-stimeout', '10000000']
        elif low.startswith(('http://', 'https://')):
            opts += ['-timeout', '10000000']
        if is_network(self.url):
            if not for_probe:
                opts += ['-fflags', 'nobuffer', '-flags', 'low_delay']
        elif not for_probe:
            opts += ['-re', '-stream_loop', '-1']          # video file: play in real time, loop
        return opts

    def _probe(self):
        cmd = [FFPROBE_BIN, '-v', 'error', *self._input_opts(for_probe=True), '-select_streams', 'v:0',
               '-show_entries', 'stream=codec_name,width,height', '-of', 'csv=p=0', self.url]
        try:
            r = subprocess.run(cmd, capture_output=True, text=True, timeout=25)
        except subprocess.TimeoutExpired:
            self.error = 'No response from the camera within 25 s — check the IP address and that the camera is on.'
            return False
        line = next((l for l in r.stdout.splitlines() if l.strip()), '')
        parts = [p.strip() for p in line.split(',') if p.strip()]
        nums = [int(p) for p in parts if p.isdigit()]
        if len(nums) >= 2 and nums[0] > 0 and nums[1] > 0:
            self.src_w, self.src_h = nums[0], nums[1]
            self.codec = next((p for p in parts if not p.isdigit()), '')
            return True
        self.error = explain(r.stderr)
        return False

    def _open(self, max_width):
        if not FFMPEG_BIN or not FFPROBE_BIN:
            self.error = 'ffmpeg / ffprobe are not installed (sudo apt install ffmpeg).'
            return
        if not self._probe():
            return
        ow, oh = self.src_w, self.src_h
        if ow > max_width:                       # 4 MP main streams → 1280 px: less CPU, same accuracy
            ow, oh = max_width, int(round(self.src_h * max_width / self.src_w / 2.0)) * 2
        cmd = [FFMPEG_BIN, '-nostdin', '-hide_banner', '-loglevel', 'error', *self._input_opts(),
               '-i', self.url, '-map', '0:v:0', '-an', '-sn', '-dn']
        if (ow, oh) != (self.src_w, self.src_h):
            cmd += ['-vf', f'scale={ow}:{oh}']
        cmd += ['-fps_mode', 'passthrough'] if FFMPEG_VERSION >= (5, 1) else ['-vsync', 'passthrough']
        cmd += ['-f', 'rawvideo', '-pix_fmt', 'bgr24', 'pipe:1']
        self.w, self.h = ow, oh
        try:
            self.proc = subprocess.Popen(cmd, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                                         bufsize=ow * oh * 3 * 2)
        except Exception as e:
            self.error, self.proc = f'ffmpeg failed to start: {e}', None
            return
        threading.Thread(target=self._drain_stderr, daemon=True).start()

    def _drain_stderr(self):
        # always drain stderr — a full pipe would freeze ffmpeg
        try:
            for line in iter(self.proc.stderr.readline, b''):
                self._err.append(line.decode('utf-8', 'replace').strip())
        except Exception:
            pass

    def last_error(self):
        return explain('\n'.join(self._err)) if self._err else None

    @property
    def info(self):
        scaled = f' → {self.w}×{self.h}' if (self.w, self.h) != (self.src_w, self.src_h) else ''
        return f'{self.codec.upper()} {self.src_w}×{self.src_h}{scaled}'.strip()

    def isOpened(self):
        return self.proc is not None and self.proc.poll() is None and self.w > 0

    def read(self):
        if self.proc is None:
            return False, None
        n = self.w * self.h * 3
        try:
            raw = self.proc.stdout.read(n)
        except Exception:
            return False, None
        if not raw or len(raw) < n:
            return False, None
        return True, np.frombuffer(raw, dtype=np.uint8).reshape((self.h, self.w, 3))

    def release(self):
        if self.proc:
            try:
                self.proc.kill()
                self.proc.wait(timeout=3)
            except Exception:
                pass
            self.proc = None


def _cv2_capture(url):
    params = []
    for name in ('CAP_PROP_OPEN_TIMEOUT_MSEC', 'CAP_PROP_READ_TIMEOUT_MSEC'):
        if hasattr(cv2, name):
            params += [getattr(cv2, name), 10000]
    try:
        return cv2.VideoCapture(url, cv2.CAP_FFMPEG, params)
    except Exception:
        return cv2.VideoCapture(url, cv2.CAP_FFMPEG)


def open_capture(url, max_width=MAX_WIDTH):
    """(capture, None) on success, (None, human-readable error) otherwise."""
    if url:
        err = None
        if FFMPEG_BIN and FFPROBE_BIN:
            cap = FFmpegStream(url, max_width)
            if cap.isOpened():
                return cap, None
            err = cap.error
            cap.release()
            if err and any(k in err for k in ('401', '404', 'refused', 'unreachable', 'Unknown camera host',
                                              'No response')):
                return None, err                 # OpenCV would fail the same way, only slower
        cap = _cv2_capture(url)
        if cap.isOpened():
            return cap, None
        cap.release()
        return None, err or 'Could not open the stream. Check the URL, credentials and network.'
    cap = cv2.VideoCapture(0)
    if cap.isOpened():
        return cap, None
    cap.release()
    return None, 'No local webcam on this server — enter the camera RTSP URL.'


def test_url(url, timeout=30):
    result = {'ok': False, 'msg': f'No answer within {timeout} s.'}

    def _try():
        cap, err = open_capture(url)
        if cap is None:
            result.update(ok=False, msg=err)
            return
        try:
            ok, frame = False, None
            for _ in range(50):                    # allow a few frames for the first keyframe
                ok, frame = cap.read()
                if ok:
                    break
            if ok:
                info = cap.info if isinstance(cap, FFmpegStream) else f'{frame.shape[1]}×{frame.shape[0]} (OpenCV)'
                result.update(ok=True, msg=f'Connected — receiving video ({info}).')
            else:
                last = cap.last_error() if isinstance(cap, FFmpegStream) else None
                result.update(ok=False, msg=last or 'Camera answered but sent no video. Check the stream path.')
        finally:
            cap.release()

    t = threading.Thread(target=_try, daemon=True)
    t.start()
    t.join(timeout=timeout)
    return result


# ─────────────────────────── frame grabber ───────────────────────────
class Grabber:
    """Reads continuously in its own thread and keeps only the newest frame."""

    def __init__(self, url, max_width=MAX_WIDTH):
        self.url, self.max_width = url, max_width
        self.cap = None
        self.lock = threading.Lock()
        self.frame, self.frame_id, self.frame_at = None, 0, 0.0
        self.state, self.error, self.info = 'connecting', None, ''
        self.ever_connected = False
        self.running = True
        self.reconnects = 0
        self.thread = threading.Thread(target=self._run, daemon=True)

    def start(self):
        self.thread.start()

    def latest(self):
        with self.lock:
            return self.frame, self.frame_id, self.frame_at

    def _run(self):
        delay = 2
        while self.running:
            cap, err = open_capture(self.url, self.max_width)
            if not self.running:
                if cap:
                    cap.release()
                break
            if cap is None:
                self.error = err
                if not self.ever_connected:          # wrong URL / camera off: report it, don't loop
                    self.state = 'error'
                    self.running = False
                    return
                self.state = 'reconnecting'
                time.sleep(delay)
                delay = min(delay * 2, 30)
                continue
            self.cap = cap
            self.info = cap.info if isinstance(cap, FFmpegStream) else 'OpenCV'
            self.state, self.error, delay = 'live', None, 2
            self.ever_connected = True
            fails = 0
            while self.running:
                ok, frame = cap.read()
                if not ok:
                    fails += 1
                    if fails >= 3 or (isinstance(cap, FFmpegStream) and not cap.isOpened()):
                        break
                    time.sleep(0.05)
                    continue
                fails = 0
                if frame.shape[1] > self.max_width:
                    h = int(round(frame.shape[0] * self.max_width / frame.shape[1]))
                    frame = cv2.resize(frame, (self.max_width, h), interpolation=cv2.INTER_AREA)
                with self.lock:
                    self.frame, self.frame_at = frame, time.time()
                    self.frame_id += 1
            last = cap.last_error() if isinstance(cap, FFmpegStream) else None
            self._release()
            if self.running:
                self.reconnects += 1
                self.state = 'reconnecting'
                self.error = last or 'Stream interrupted — reconnecting…'
                time.sleep(1)
        self._release()
        if self.state != 'error':
            self.state = 'stopped'

    def watchdog(self):
        """Restart ffmpeg if it stops delivering frames without exiting."""
        if (self.state == 'live' and self.frame_at and time.time() - self.frame_at > STALL_SECONDS
                and isinstance(self.cap, FFmpegStream)):
            self.frame_at = time.time()
            self.cap.release()

    def _release(self):
        cap, self.cap = self.cap, None
        if cap is not None:
            try:
                cap.release()
            except Exception:
                pass

    def stop(self):
        self.running = False
        if isinstance(self.cap, FFmpegStream):
            self.cap.release()                       # unblocks a pending read at once


# ─────────────────────────── session ───────────────────────────
class CameraSession:
    """
    One running camera.

    gallery_fn()   → face.Gallery for this hall (called inside this thread)
    on_event(det)  → {'result', 'kind', 'saved'}; called once per confirmed student per key
    epoch_fn()     → value that, when it changes, allows the same student to be recorded
                     again (dining: (date, meal)); refreshed every 5 s
    rearm_seconds  → a student unseen for this long counts as a new passage (gate)
    """

    def __init__(self, key, hall, slot, url, label, gallery_fn, on_event=None, threshold=0.45,
                 det_size=320, epoch_fn=None, epoch_label=None, rearm_seconds=None, auto=False,
                 started_by='', max_width=MAX_WIDTH):
        self.key, self.hall, self.slot, self.url, self.label = key, hall, slot, url, label
        self.gallery_fn, self.on_event, self.threshold, self.det_size = gallery_fn, on_event, threshold, det_size
        self.epoch_fn, self.epoch_label, self.rearm = epoch_fn, epoch_label, rearm_seconds
        self.auto, self.started_by = auto, started_by
        self.grabber = Grabber(url, max_width)
        self.gallery, self.gallery_ver = None, -1
        self.epoch = None
        self.events = deque(maxlen=80)
        self.saved = 0
        self.tracks, self.fired, self.last_kind = {}, set(), {}
        self.annot, self.annot_id = None, 0
        self._jpeg, self._jpeg_id, self._jpeg_lock = None, -1, threading.Lock()
        self._ticks = deque(maxlen=20)
        self.faces_in_view = 0
        self.running, self.error = True, None
        self.started_at = datetime.now()
        self.thread = threading.Thread(target=self._run, daemon=True, name=f'camera-{key}')

    @property
    def source(self):
        return mask_url(self.url)

    def start(self):
        self.grabber.start()                       # connect while faces load
        self.thread.start()

    def alive(self):
        return self.running and self.thread.is_alive()

    # ── main loop ──
    def _load_gallery(self):
        ver = face.gallery_version()
        g = self.gallery_fn()
        self.gallery, self.gallery_ver = g, ver

    def _run(self):
        try:
            self._load_gallery()
            last_id, last_ver_check, epoch_at = 0, time.time(), 0.0
            min_dt = 1.0 / MAX_INFER_FPS
            while self.running:
                g = self.grabber
                if g.state == 'error':
                    self.error = g.error
                    break
                g.watchdog()
                now = time.time()
                if now - last_ver_check > 10:
                    last_ver_check = now
                    if face.gallery_version() != self.gallery_ver:
                        self._load_gallery()
                if self.epoch_fn and now - epoch_at > 5:
                    epoch_at = now
                    try:
                        self.epoch = self.epoch_fn()
                    except Exception as e:
                        print(f'[camera {self.key}] epoch error: {e}')
                frame, fid, _ = g.latest()
                if frame is None or fid == last_id:
                    time.sleep(0.02)
                    continue
                last_id = fid
                t0 = time.time()
                self._process(frame)
                self._ticks.append(time.time())
                dt = time.time() - t0
                if dt < min_dt:
                    time.sleep(min_dt - dt)
        except Exception as ex:
            self.error = f'Runtime error: {ex}'
            traceback.print_exc()
        finally:
            self.running = False
            self.grabber.stop()

    def _process(self, frame):
        img = frame.copy()
        faces = face.detect(img, self.det_size) if face.INSIGHTFACE_AVAILABLE else []
        now = time.time()
        self.faces_in_view = len(faces)
        # labels are sized for the frame so they stay readable when the feed is shown small
        fs = max(0.6, img.shape[1] / 1000.0)
        th = max(1, int(round(fs * 1.6)))
        lw = max(2, img.shape[1] // 480)
        for f in faces:
            x1, y1, x2, y2 = (int(v) for v in f.bbox)
            emb = getattr(f, 'normed_embedding', None)
            if f.too_small or emb is None:
                color, text = (0, 190, 255), 'too far'
            else:
                margin = face.SMALL_FACE_MARGIN if (x2 - x1) < face.SMALL_FACE_PX else face.MARGIN
                hit, sim = self.gallery.match(emb, self.threshold, margin) if self.gallery else (None, 0.0)
                if hit:
                    self._sighting(hit, sim, now)
                    kind = self.last_kind.get(hit['user_id'])
                    color = (40, 40, 230) if kind == 'bad' else (0, 200, 0)
                    text = f"{hit['meal_id']} {hit['name'].split()[0]} {sim:.2f}" + (' NO MEAL' if kind == 'bad' else '')
                else:
                    color, text = (60, 60, 200), 'Unknown'
            cv2.rectangle(img, (x1, y1), (x2, y2), color, lw)
            (tw, tht), _ = cv2.getTextSize(text, cv2.FONT_HERSHEY_SIMPLEX, fs * 0.7, th)
            pad = int(6 * fs)
            top = max(y1 - tht - 2 * pad, 0)
            cv2.rectangle(img, (x1, top), (x1 + tw + 2 * pad, top + tht + 2 * pad), color, -1)
            cv2.putText(img, text, (x1 + pad, top + tht + pad), cv2.FONT_HERSHEY_SIMPLEX, fs * 0.7,
                        (255, 255, 255), th, cv2.LINE_AA)
        head = f"{self.label} | {datetime.now():%H:%M:%S}"
        if self.epoch_label:
            head += f' | {self.epoch_label(self.epoch)}'
        (tw, tht), _ = cv2.getTextSize(head, cv2.FONT_HERSHEY_SIMPLEX, fs * 0.8, th)
        pad = int(8 * fs)
        cv2.rectangle(img, (0, 0), (tw + 2 * pad, tht + 2 * pad), (20, 20, 20), -1)
        cv2.putText(img, head, (pad, tht + pad), cv2.FONT_HERSHEY_SIMPLEX, fs * 0.8, (80, 230, 255), th, cv2.LINE_AA)
        self.annot = img
        self.annot_id += 1

    def _sighting(self, hit, sim, now):
        uid = hit['user_id']
        tr = self.tracks.get(uid)
        if tr is None:
            tr = self.tracks[uid] = {'hits': deque(maxlen=12), 'last': 0.0, 'visit': 0, 'cool': 0.0}
        if self.rearm and tr['last'] and now - tr['last'] > self.rearm:
            tr['visit'] += 1                         # left and came back → a new passage
        tr['last'] = now
        tr['hits'].append(now)
        if sum(1 for t in tr['hits'] if now - t <= CONFIRM_WINDOW) < CONFIRM_HITS or now < tr['cool']:
            return
        key = (uid, self.epoch, tr['visit'])
        if key in self.fired:
            return
        self.fired.add(key)
        det = {'user_id': uid, 'student_id': hit['student_id'], 'name': hit['name'], 'meal_id': hit['meal_id'],
               'confidence': round(sim, 3), 'at': datetime.now(), 'epoch': self.epoch}
        try:
            out = self.on_event(det) if self.on_event else {'result': 'Recognised', 'kind': 'ok', 'saved': False}
        except Exception as e:
            self.fired.discard(key)                  # retry after a short pause (e.g. database busy)
            tr['cool'] = now + 5
            out = {'result': f'Not saved: {e}', 'kind': 'bad', 'saved': False}
            traceback.print_exc()
        self.last_kind[uid] = out.get('kind')
        self.saved += bool(out.get('saved'))
        self.events.appendleft({k: v for k, v in det.items() if k not in ('at', 'epoch')}
                               | {'time': det['at'].strftime('%H:%M:%S'), **out})

    def rearm_student(self, uid):
        tr = self.tracks.get(uid)
        if tr:
            tr['visit'] += 1
            tr['hits'].clear()

    # ── output ──
    def state(self):
        g = self.grabber
        if self.error or g.state == 'error':
            return 'error'
        if not self.running:
            return 'stopped'
        if g.state == 'connecting':
            return 'connecting'
        if self.gallery is None:
            return 'loading'
        if g.state == 'reconnecting':
            return 'reconnecting'
        return 'live'

    def jpeg(self):
        with self._jpeg_lock:
            if self.annot is not None and self._jpeg_id != self.annot_id:
                ok, buf = cv2.imencode('.jpg', self.annot, [cv2.IMWRITE_JPEG_QUALITY, 78])
                if ok:
                    self._jpeg, self._jpeg_id = buf.tobytes(), self.annot_id
            return self._jpeg, self._jpeg_id

    def fps(self):
        t = self._ticks
        return round((len(t) - 1) / (t[-1] - t[0]), 1) if len(t) > 2 and t[-1] > t[0] else 0.0

    def status(self):
        st = self.state()
        g = self.grabber
        warn = None
        if face.INSIGHTFACE_AVAILABLE and st == 'live' and face.get_engine() is None:
            warn = 'Face engine failed to load: ' + (face.engine_status()['error'] or 'unknown error')
        elif st == 'live' and self.gallery is not None and not len(self.gallery):
            warn = 'No student face photos found for this hall — nobody can be recognised yet.'
        return {
            'running': self.running, 'state': st, 'connecting': st in ('connecting', 'loading'),
            'error': self.error or (g.error if st in ('error', 'reconnecting') else None), 'warning': warn,
            'source': self.source, 'info': g.info, 'gallery': len(self.gallery) if self.gallery else 0,
            'fps': self.fps(), 'faces': self.faces_in_view, 'saved': self.saved, 'auto': self.auto,
            'reconnects': g.reconnects, 'started_at': self.started_at.strftime('%I:%M %p'),
            'frame_age': round(time.time() - g.frame_at, 1) if g.frame_at else None,
            'detections': list(self.events)[:50],
        }

    def stop(self):
        self.running = False
        self.grabber.stop()

    def join(self, timeout=5):
        for t in (self.thread, self.grabber.thread):
            if t.is_alive() and t is not threading.current_thread():
                t.join(timeout)


# ─────────────────────────── registry ───────────────────────────
_sessions = {}
_lock = threading.Lock()


def get(key):
    return _sessions.get(key)


def sessions():
    return dict(_sessions)


def running_keys():
    return [k for k, s in _sessions.items() if s.alive()]


def start(key, **kwargs):
    """Start a camera (or return the one already running). → (session, created)"""
    with _lock:
        s = _sessions.get(key)
        if s and s.alive():
            return s, False
        if s:
            s.stop()
            _retired.append(s)
        s = CameraSession(key, **kwargs)
        _sessions[key] = s
    s.start()
    return s, True


_retired = deque(maxlen=50)      # stopped sessions whose threads may still be finishing


def stop(key, wait=3.0):
    with _lock:
        s = _sessions.pop(key, None)
    if s:
        s.stop()
        _retired.append(s)
        s.join(wait)                 # let the current recognition pass finish
    return s


def stop_all(timeout=5):
    """Stop every camera and wait for its threads (clean shutdown, no native crash on exit)."""
    for k in list(_sessions):
        stop(k, wait=0)
    for sess in list(_retired):
        sess.join(timeout)


atexit.register(stop_all)


def rearm(key, uid):
    s = _sessions.get(key)
    if s:
        s.rearm_student(uid)


def _placeholder(lines, color=(0, 200, 230)):
    img = np.full((360, 640, 3), 18, dtype=np.uint8)
    y = max(90, 170 - len(lines) * 14)
    for i, line in enumerate(lines):
        cv2.putText(img, line, (28, y), cv2.FONT_HERSHEY_SIMPLEX, 0.8 if i == 0 else 0.5,
                    color if i == 0 else (175, 175, 175), 2 if i == 0 else 1, cv2.LINE_AA)
        y += 36 if i == 0 else 24
    _, buf = cv2.imencode('.jpg', img)
    return buf.tobytes()


def _wrap(text, width=60):
    words, lines, cur = (text or '').split(), [], ''
    for w in words:
        if len(cur) + len(w) + 1 > width:
            lines.append(cur)
            cur = w
        else:
            cur = (cur + ' ' + w).strip()
    return lines + ([cur] if cur else [])


def mjpeg(key):
    """multipart/x-mixed-replace stream; sends a frame only when a new one exists."""
    def part(jpg):
        return b'--frame\r\nContent-Type: image/jpeg\r\nContent-Length: ' + str(len(jpg)).encode() \
            + b'\r\n\r\n' + jpg + b'\r\n'

    last_id, last_sent = -1, 0.0
    while True:
        s = _sessions.get(key)
        if s is None:
            break
        st = s.state()
        if st in ('error', 'stopped', 'connecting', 'loading', 'reconnecting'):
            msg = {'error': ['CAMERA ERROR'] + _wrap(s.error or s.grabber.error),
                   'stopped': ['Camera stopped'],
                   'connecting': ['Connecting to camera...', s.source[:70]],
                   'loading': ['Loading student faces...', 'first start can take a minute'],
                   'reconnecting': ['Reconnecting...'] + _wrap(s.grabber.error)}[st]
            yield part(_placeholder(msg, (60, 60, 230) if st == 'error' else (0, 200, 230)))
            if st in ('error', 'stopped'):
                time.sleep(1.5)
                if not s.running:
                    break
            time.sleep(0.5)
            last_id = -1
            continue
        jpg, jid = s.jpeg()
        if jpg is not None and (jid != last_id or time.time() - last_sent > 2):
            yield part(jpg)
            last_id, last_sent = jid, time.time()
        time.sleep(0.03)

"""Start the legacy Flask app on :5401 with private data folders (used by check.sh)."""
import os
import sys
from collections import defaultdict

from werkzeug.routing import Rule

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'python-flask'))
from app import create_app  # noqa: E402
from app.config import Config  # noqa: E402

d = sys.argv[1]


class C(Config):
    FACES_DIR, AVATARS_DIR, EXPORTS_DIR, ATTACH_DIR = d + '/faces', d + '/avatars', d + '/exports', d + '/attachments'


app = create_app(C)

# Features added after the C++ rewrite (food routine, camera stream lookup) are used by the shared
# templates. Stub them here so those pages still render; run_lib.norm() removes their output from
# both servers' pages before comparing.
for rule, endpoint in (('/routine/<hall>', 'routine.edit'), ('/cameras/api/streams', 'cameras.streams')):
    app.url_map.add(Rule(rule, endpoint=endpoint, methods=['GET', 'POST']))
    app.view_functions[endpoint] = lambda **kw: ('', 404)
app.jinja_env.globals.update(
    food_routine=lambda hall: {'meals': [], 'rows': []},
    todays_menu=lambda hall: {'by_key': defaultdict(lambda: {'text': '', 'posted': False})})

app.run(port=5401, threaded=True)

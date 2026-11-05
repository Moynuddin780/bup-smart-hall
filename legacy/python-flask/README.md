# Legacy Python (Flask) backend — reference only

This is the original Python implementation. The production backend is now the C++ server in
`../../backend`, which serves the same pages from `../../frontend` and uses the same database
(`../../instance/smarthall.db`) and data folders.

It is kept so behaviour can be compared page-by-page with the C++ server. To run it (development only):

    cd legacy/python-flask
    ../../.venv/bin/pip install -r requirements.txt
    PORT=5001 ../../.venv/bin/python run.py

Do not run both servers against the same database in production.

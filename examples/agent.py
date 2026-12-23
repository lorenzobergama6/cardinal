"""Small standard-library client for Cardinal's JSON-lines protocol.

Run cardinal-cli skill from a project to install the bundled agent instructions.
Set CARDINAL_CONNECTION or CARDINAL_CONNECTION_STRING and run
python examples/agent.py ./build/cardinal-cli
"""
from contextlib import contextmanager
import itertools
import json
import subprocess
import sys


class DatabaseError(RuntimeError):
    def __init__(self, response):
        self.response = response
        super().__init__(response["error"]["message"])


@contextmanager
def session(executable):
    """Issue one request at a time. Use an independent reader for async cancel."""
    caps = json.loads(subprocess.check_output([executable, "capabilities"]))
    if caps["protocol_version"] != 1 or "open" not in caps["serve_ops"]:
        raise RuntimeError("Unsupported protocol")
    with subprocess.Popen([executable, "serve", "--read-only"], stdin=subprocess.PIPE,
                          stdout=subprocess.PIPE, text=True, encoding="utf-8") as process:
        ids = itertools.count(1)

        def receive():
            line = process.stdout.readline()
            if not line:
                raise RuntimeError("Session closed")
            response = json.loads(line)
            if not response["ok"]:
                raise DatabaseError(response)
            return response

        def request(op, **fields):
            seq = next(ids)
            print(json.dumps(dict(fields, id=seq, op=op), allow_nan=False),
                  file=process.stdin, flush=True)
            response = receive()
            if response["id"] != seq:
                raise RuntimeError("Mismatched reply")
            return response

        if receive()["event"] != "ready":
            raise RuntimeError("Missing handshake")
        try:
            yield request
        finally:
            if process.poll() is None:
                request("quit")


def connection_info(request):
    """Return driver-reported properties. A missing value means unknown."""
    return dict(request("info")["rows"])


def pages(request, sql, params, size=100):
    response = request("open", sql=sql, params=params, max_rows=size)
    try:
        while True:
            yield response
            if not response["has_more"]:
                break
            response = request("fetch", max_rows=size)
    finally:
        if response["has_more"]:
            request("close_cursor")


if __name__ == "__main__":
    with session(sys.argv[1] if len(sys.argv) > 1 else "cardinal-cli") as call:
        for page in pages(call, "SELECT ? AS n UNION ALL SELECT ?", [1, 2], size=1):
            print(json.dumps({"columns": page["columns"], "rows": page["rows"]}))

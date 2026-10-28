#!/usr/bin/env python3
"""handshake_server.py - the PC side of the WP5 secure channel (T5.4.1).

The board connects as a TCP client and runs docs/wp5-protocol-spec.md's
three flights against this server - the peer the handshake-test image's
`handshake` rows are measured against (first run on hardware: WBS M7).

  python host/handshake_server.py                 # listen on 0.0.0.0:5001
  python host/handshake_server.py --port 5001

Then build the firmware pointing at this machine:

  west build -b nucleo_h753zi . -d build/handshake-test -p always -- \
      -DIMAGE=handshake-test -DPEER_IP=<this-pc-ip>

Needs the dev keys tools/gen_handshake_keys.py generates (tracked at
host/pqbench/handshake_dev_keys.json) and their public halves pinned
into src/handshake.c's handshake_pinned_keys[] - both already done for the
three default profiles; regenerate only if you want a different key.

The server itself lives in pqbench/handshake_server.py so the GUI's
"Handshake server" page can start, stop and watch it too (T5.4.6); this file
is the command-line front end over the same object, same shape as
echo_server.py. Only one of the two can hold the port at a time.
"""
from __future__ import annotations

import argparse
import pathlib
import sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))

from pqbench.handshake_server import DEFAULT_HOST, DEFAULT_PORT, serve_forever  # noqa: E402


def main() -> int:
    p = argparse.ArgumentParser(description=__doc__,
                                formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--host", default=DEFAULT_HOST, help="bind address")
    p.add_argument("--port", type=int, default=DEFAULT_PORT)
    args = p.parse_args()
    serve_forever(args.host, args.port)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

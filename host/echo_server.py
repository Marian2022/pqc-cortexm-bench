#!/usr/bin/env python3
"""echo_server.py - the PC side of the Stage 3 transport bring-up.

The board connects as a TCP client and echoes payloads back and forth so the
bare transport round trip can be measured before TLS adds its own cost. That
figure is what later lets handshake latency be reported net of transport.

Deliberately trivial: every byte received is sent straight back. The device
verifies the echo matches, so corruption or truncation shows up as a failed
self-test rather than a suspiciously fast round trip.

  python host/echo_server.py                 # listen on 0.0.0.0:5001
  python host/echo_server.py --port 5001 --verbose

Then build the firmware pointing at this machine:

  west build -b nucleo_h753zi . -d build/net-test -p always -- \
      -DIMAGE=net-test -DPEER_IP=<this-pc-ip>

Check first that the PC and the board are on the same subnet as
conf/net.conf's static address (192.168.1.50/24 by default), and that the
firewall allows inbound TCP on the port - a blocked port looks exactly like a
dead link from the device side.

The server itself lives in pqbench/server.py so the GUI can start, stop and
watch it too; this file is the command-line front end over the same object.
"""
from __future__ import annotations

import argparse
import pathlib
import sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))

from pqbench.server import DEFAULT_HOST, DEFAULT_PORT, serve_forever  # noqa: E402


def main() -> int:
    p = argparse.ArgumentParser(description=__doc__,
                                formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--host", default=DEFAULT_HOST, help="bind address")
    p.add_argument("--port", type=int, default=DEFAULT_PORT)
    p.add_argument("--verbose", action="store_true",
                   help="log every echoed chunk")
    args = p.parse_args()
    serve_forever(args.host, args.port, args.verbose)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

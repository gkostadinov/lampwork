# SPDX-License-Identifier: Apache-2.0
"""Starts the lampwork command: ``python3 tools/lampwork <command> ...`` (or ``python3 -m lampwork`` from tools/)."""

import os
import sys


def _main() -> int:
    """Puts tools/ on the import path in place of this folder (whose module names aren't meant to be top-level), then
    runs the command line."""
    if sys.version_info < (3, 9):
        sys.stderr.write("lampwork: needs Python 3.9 or later (this is %d.%d)\n" % sys.version_info[:2])
        return 2
    here = os.path.dirname(os.path.abspath(__file__))
    tools = os.path.dirname(here)
    sys.path[:] = [p for p in sys.path if os.path.abspath(p or ".") != here]
    if tools not in sys.path:
        sys.path.insert(0, tools)
    from lampwork import procs
    from lampwork.cli import main

    procs.on_signals()  # (a SIGTERM stops the build or run it started, not only this process)
    return main()


if __name__ == "__main__":
    sys.exit(_main())

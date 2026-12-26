#!/usr/bin/env python3
"""Build the wdos kernel, sample programs, guest toolchain and a bootable SSD image.

Usage:
    python Examples/wdos/build.py [--out DIR] [--volume-blocks N] [--memory-size N]
                                  [--config FILE] [--skip-toolchain] [--run]

Build submodules, required files and installed file layout are defined in
Examples/wdos/build_manifest.json. Pass --config <json> to overlay a custom
layout or submodule selection on top of the default manifest.
"""
from __future__ import annotations

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))

from wdos_build import Builder, main

__all__ = ["Builder", "main"]

if __name__ == "__main__":
    raise SystemExit(main())

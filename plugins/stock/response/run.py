# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Supple Audio
"""plugin.<name>.response: run <name>.py's checks against the built plugin.

    run.py <name> --sandbox <slug>-sandbox --plugin <Artifact>.clap --work <scratch folder>
"""

import sys
from pathlib import Path

sys.dont_write_bytecode = True  # leave no __pycache__ in the source tree
sys.path.insert(0, str(Path(__file__).resolve().parent))  # the check modules import harness

import harness  # noqa: E402

sys.exit(harness.main())

#!/usr/bin/env python3
"""Regression contract for a board-local, relocatable bootstrap."""

from pathlib import Path
import unittest


ROOT = Path(__file__).resolve().parents[2]
SCRIPT = ROOT / "scripts" / "bootstrap_workspace.sh"


class BootstrapWorkspaceContractTests(unittest.TestCase):
    def test_moved_or_linked_venv_fails_before_activation(self):
        text = SCRIPT.read_text()
        before = text[:text.index("source .venv/bin/activate")]
        for guard in ("-L .venv", "-L .west", ".venv/pyvenv.cfg", ".venv/bin/activate",
                      'python3 -m venv "$WORKSPACE_DIR/.venv"'):
            self.assertIn(guard, before)
        self.assertNotIn("rm -rf", text)

    def test_bootstrap_installs_the_pinned_ninja_binary(self):
        text = SCRIPT.read_text()
        self.assertIn('source "$PROJECT_DIR/toolchain.lock"', text)
        self.assertIn('"ninja==$NINJA_PACKAGE_VERSION"', text)
        self.assertIn("scripts/robot_dependencies.py", text)

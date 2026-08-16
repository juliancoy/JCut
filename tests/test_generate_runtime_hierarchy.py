#!/usr/bin/env python3

from __future__ import annotations

import importlib.util
import json
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path


SCRIPT = Path(__file__).resolve().parents[1] / "scripts" / "generate_runtime_hierarchy.py"
VIEWER_SERVER = Path(__file__).resolve().parents[1] / "scripts" / "serve_runtime_hierarchy.py"
SPEC = importlib.util.spec_from_file_location("generate_runtime_hierarchy", SCRIPT)
assert SPEC and SPEC.loader
generator = importlib.util.module_from_spec(SPEC)
sys.modules["generate_runtime_hierarchy"] = generator
SPEC.loader.exec_module(generator)


class GenerateRuntimeHierarchyTest(unittest.TestCase):
    def create_capture_fixture(self, root: Path) -> Path:
        build_dir = root / "build"
        build_dir.mkdir(parents=True)
        (build_dir / "testbin").write_text("#!/bin/sh\nexit 0\n", encoding="utf-8")
        (build_dir / "testbin").chmod(0o755)
        capture = root / "capture"
        capture.mkdir()
        (capture / "summary.txt").write_text(
            "\n".join([
                "JCut call stack capture",
                "timestamp: 2026-08-16T18:30:00+00:00",
                f"repo_root: {root}",
                "event: cycles:u",
                "frequency_hz: 999",
                "call_graph: fp",
                "perf_record_status: 0",
                "mode: launch",
                "command: ./build/testbin --demo",
                "",
                "artifacts:",
                f"  perf_script: {capture / 'perf-script.txt'}",
            ]) + "\n",
            encoding="utf-8",
        )
        (capture / "perf-script.txt").write_text(
            "\n".join([
                "testbin 100/100 [000] 1.000000: cycles:",
                f"        1000 leafLocal+0x4 ({build_dir / 'testbin'})",
                f"        0ff0 childLocal+0x3 ({build_dir / 'testbin'})",
                f"        0fe0 rootLocal+0x2 ({build_dir / 'testbin'})",
                "",
                "testbin 100/100 [000] 1.000100: cycles:",
                f"        1001 leafLocal+0x8 ({build_dir / 'testbin'})",
                f"        0ff0 childLocal+0x3 ({build_dir / 'testbin'})",
                f"        0fe0 rootLocal+0x2 ({build_dir / 'testbin'})",
                "",
                "testbin 100/100 [000] 1.000200: cycles:",
                "        2000 extLeaf+0x1 (/bin/sh)",
                f"        0ff0 childLocal+0x3 ({build_dir / 'testbin'})",
                f"        0fe0 rootLocal+0x2 ({build_dir / 'testbin'})",
                "",
            ]) + "\n",
            encoding="utf-8",
        )
        return capture

    def run_generator(self, root: Path, capture: Path, output: Path, *extra: str) -> subprocess.CompletedProcess[str]:
        return subprocess.run(
            [
                sys.executable,
                str(SCRIPT),
                "--root", str(root),
                "--output-dir", str(output),
                "--input-dir", str(capture),
                *extra,
            ],
            capture_output=True,
            text=True,
            check=False,
        )

    def test_generator_builds_runtime_hierarchy_and_viewer(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            capture = self.create_capture_fixture(root)
            output = root / "report"

            result = self.run_generator(root, capture, output)

            self.assertEqual(result.returncode, 0, result.stderr)
            payload = json.loads((output / "runtime_hierarchy.json").read_text(encoding="utf-8"))
            self.assertEqual(payload["schema"], generator.SCHEMA)
            self.assertEqual(payload["summary"]["samples"], 3)
            self.assertEqual(payload["summary"]["unique_stacks"], 2)
            self.assertEqual(payload["summary"]["frames"], 4)
            self.assertEqual(payload["summary"]["local_frames"], 3)
            self.assertEqual(payload["summary"]["cross_binary_edges"], 1)

            node_by_symbol = {item["symbol"]: item for item in payload["nodes"]}
            self.assertEqual(node_by_symbol["rootLocal"]["inclusive_samples"], 3)
            self.assertEqual(node_by_symbol["childLocal"]["inclusive_samples"], 3)
            self.assertEqual(node_by_symbol["leafLocal"]["self_samples"], 2)
            self.assertEqual(node_by_symbol["extLeaf"]["self_samples"], 1)
            self.assertTrue(node_by_symbol["rootLocal"]["primary_executable"])
            self.assertFalse(node_by_symbol["extLeaf"]["local"])

            edge_by_pair = {
                (payload_node["symbol"], target_node["symbol"]): edge["samples"]
                for edge in payload["edges"]
                for payload_node in [node_by_symbol[next(item["symbol"] for item in payload["nodes"] if item["id"] == edge["source"])]]
                for target_node in [node_by_symbol[next(item["symbol"] for item in payload["nodes"] if item["id"] == edge["target"])]]
            }
            self.assertEqual(edge_by_pair[("rootLocal", "childLocal")], 3)
            self.assertEqual(edge_by_pair[("childLocal", "leafLocal")], 2)
            self.assertEqual(edge_by_pair[("childLocal", "extLeaf")], 1)

            binary_edge = next(edge for edge in payload["binary_edges"] if edge["cross_binary"])
            self.assertEqual(binary_edge["samples"], 1)
            self.assertTrue((output / "index.html").is_file())
            self.assertTrue((output / "app.css").is_file())
            self.assertTrue((output / "app.js").is_file())

            viewer_check = subprocess.run(
                [
                    sys.executable,
                    str(VIEWER_SERVER),
                    "--root", str(root),
                    "--output-dir", str(output),
                    "--check",
                ],
                capture_output=True,
                text=True,
                check=False,
            )
            self.assertEqual(viewer_check.returncode, 0, viewer_check.stderr)
            self.assertIn("Viewer artifacts are valid", viewer_check.stdout)

    def test_check_current_rejects_modified_viewer_asset(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            capture = self.create_capture_fixture(root)
            output = root / "report"
            result = self.run_generator(root, capture, output)
            self.assertEqual(result.returncode, 0, result.stderr)
            (output / "app.js").write_text("modified", encoding="utf-8")

            current = self.run_generator(root, capture, output, "--check-current")

            self.assertEqual(current.returncode, 4)
            self.assertIn("viewer asset differs from its source: app.js", current.stderr)

    def test_check_current_accepts_existing_capture_without_input_mode(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            capture = self.create_capture_fixture(root)
            output = root / "report"
            result = self.run_generator(root, capture, output)
            self.assertEqual(result.returncode, 0, result.stderr)

            current = subprocess.run(
                [
                    sys.executable,
                    str(SCRIPT),
                    "--root", str(root),
                    "--output-dir", str(output),
                    "--check-current",
                ],
                capture_output=True,
                text=True,
                check=False,
            )

            self.assertEqual(current.returncode, 0, current.stderr)
            self.assertIn("Artifact is current", current.stdout)


if __name__ == "__main__":
    unittest.main()

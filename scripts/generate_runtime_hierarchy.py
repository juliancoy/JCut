#!/usr/bin/env python3
"""Generate a sampled runtime hierarchy from a perf call-stack capture."""

from __future__ import annotations

import argparse
import datetime as dt
import hashlib
import json
import re
import shlex
import shutil
import subprocess
import sys
from collections import Counter
from pathlib import Path
from typing import Any, Iterable, NamedTuple


SCHEMA = "jcut_runtime_hierarchy_v1"
VIEWER_SCHEMA = "jcut_runtime_hierarchy_viewer_v1"
GENERATOR_VERSION = "1"
VIEWER_ASSET_NAMES = ("index.html", "app.css", "app.js")
FRAME_RE = re.compile(
    r"^\s*(?P<ip>[0-9A-Fa-f]+)\s+(?P<symbol>.+?)\s+\((?P<dso>[^()]*)\)\s*$"
)
SYMBOL_RE = re.compile(r"^(?P<name>.+?)(?:\+0x(?P<offset>[0-9A-Fa-f]+))?$")
BUILD_ID_RE = re.compile(r"Build ID:\s*([0-9a-fA-F]+)")


class Frame(NamedTuple):
    id: str
    symbol: str
    dso: str
    dso_display: str
    origin: str
    local: bool
    ip: str | None
    symbol_offset: str | None


def parse_args(argv: list[str]) -> argparse.Namespace:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--root", type=Path, default=Path(__file__).resolve().parent.parent)
    parser.add_argument("--output-dir", type=Path, default=Path("build/runtime-hierarchy"))
    parser.add_argument("--input-dir", type=Path,
                        help="capture directory produced by scripts/capture_callstacks.sh")
    parser.add_argument("--pid", type=int, help="attach to an existing process and capture stacks first")
    parser.add_argument("--duration", type=int, default=15,
                        help="capture duration in seconds when using --pid (default: 15)")
    parser.add_argument("--freq", type=int, default=999,
                        help="perf sample frequency when capturing live (default: 999)")
    parser.add_argument("--call-graph", choices=("fp", "dwarf"), default="fp",
                        help="perf call-graph mode for live capture (default: fp)")
    parser.add_argument("--event", default="cycles:u",
                        help="perf event for live capture (default: cycles:u)")
    parser.add_argument("--top-stacks", type=int, default=40,
                        help="number of hottest unique stacks to record (default: 40)")
    parser.add_argument("--keep-external", action="store_true",
                        help="preserve external frames in the local-function view instead of collapsing them out")
    parser.add_argument("--check-current", action="store_true",
                        help="verify the existing artifact against the current inputs without rewriting it")
    parser.add_argument("command", nargs=argparse.REMAINDER,
                        help="command to launch under perf after --")
    args = parser.parse_args(argv)
    if args.command and args.command[0] == "--":
        args.command = args.command[1:]
    modes = int(args.input_dir is not None) + int(args.pid is not None) + int(bool(args.command))
    if args.check_current and modes == 0:
        return args
    if modes != 1:
        parser.error("choose exactly one input mode: --input-dir, --pid, or -- <command>")
    return args


def sha256_file(path: Path) -> str | None:
    if not path.is_file():
        return None
    digest = hashlib.sha256()
    with path.open("rb") as handle:
        while True:
            chunk = handle.read(1024 * 1024)
            if not chunk:
                break
            digest.update(chunk)
    return digest.hexdigest()


def read_text(path: Path) -> str:
    return path.read_text(encoding="utf-8", errors="replace")


def git_output(root: Path, *arguments: str) -> bytes:
    result = subprocess.run(
        ["git", *arguments],
        cwd=root,
        capture_output=True,
        check=False,
    )
    return result.stdout if result.returncode == 0 else b""


def git_commit(root: Path) -> str | None:
    value = git_output(root, "rev-parse", "HEAD").decode("ascii", "replace").strip()
    return value or None


def git_dirty_summary(root: Path, excluded_paths: Iterable[Path] = ()) -> tuple[bool, int, str]:
    command = ["status", "--porcelain=v1", "-z", "--untracked-files=all", "--", "."]
    for path in excluded_paths:
        try:
            relative = path.resolve().relative_to(root)
        except ValueError:
            continue
        command.append(f":(exclude){relative.as_posix()}")
        command.append(f":(exclude){relative.as_posix()}/**")
    payload = git_output(root, *command)
    entries = [entry for entry in payload.split(b"\0") if entry]
    return bool(entries), len(entries), hashlib.sha256(payload).hexdigest()


def display_path(root: Path, path: Path) -> str:
    resolved = path.resolve()
    try:
        return resolved.relative_to(root).as_posix()
    except ValueError:
        return str(resolved)


def normalize_existing_path(root: Path, raw: str) -> tuple[str, Path | None]:
    text = raw.strip()
    if not text or text.startswith("[") and text.endswith("]"):
        return text or "[unknown]", None
    path = Path(text)
    if not path.is_absolute():
        candidate = (root / path).resolve()
        if candidate.exists():
            return display_path(root, candidate), candidate
    try:
        resolved = path.resolve()
    except OSError:
        return text, None
    if resolved.exists():
        return display_path(root, resolved), resolved
    return text, None


def classify_origin(root: Path, resolved: Path | None) -> tuple[str, bool]:
    if resolved is None:
        return "special", False
    try:
        resolved.relative_to(root.resolve())
        return "local", True
    except ValueError:
        return "system", False


def sanitize_symbol(symbol: str) -> tuple[str, str | None]:
    symbol = symbol.strip()
    if not symbol:
        return "[unknown]", None
    match = SYMBOL_RE.match(symbol)
    if not match:
        return symbol, None
    return match.group("name").strip() or "[unknown]", match.group("offset")


def parse_frame(root: Path, line: str) -> Frame | None:
    match = FRAME_RE.match(line)
    if not match:
        return None
    symbol_name, symbol_offset = sanitize_symbol(match.group("symbol"))
    dso_display, resolved = normalize_existing_path(root, match.group("dso"))
    origin, local = classify_origin(root, resolved)
    frame_id = f"{dso_display}::{symbol_name}"
    return Frame(
        id=frame_id,
        symbol=symbol_name,
        dso=str(resolved) if resolved else match.group("dso").strip() or "[unknown]",
        dso_display=dso_display or "[unknown]",
        origin=origin,
        local=local,
        ip=match.group("ip"),
        symbol_offset=symbol_offset,
    )


def parse_perf_script(root: Path, path: Path) -> list[list[Frame]]:
    samples: list[list[Frame]] = []
    current: list[Frame] = []
    for raw_line in read_text(path).splitlines():
        if not raw_line.strip():
            continue
        if raw_line[:1].isspace():
            frame = parse_frame(root, raw_line)
            if frame is not None:
                current.append(frame)
            continue
        if current:
            samples.append(current)
            current = []
    if current:
        samples.append(current)
    return samples


def parse_summary(path: Path) -> dict[str, Any]:
    summary: dict[str, Any] = {"artifacts": {}}
    if not path.is_file():
        return summary
    section = summary
    for raw_line in read_text(path).splitlines():
        if not raw_line.strip():
            continue
        if raw_line.endswith(":") and not raw_line.startswith(" "):
            key = raw_line[:-1].strip().lower().replace(" ", "_")
            section = summary.setdefault(key, {})
            continue
        key, sep, value = raw_line.partition(":")
        if not sep:
            continue
        destination = section if raw_line.startswith("  ") else summary
        destination[key.strip().lower().replace(" ", "_")] = value.strip()
    if "command" in summary:
        try:
            summary["command_argv"] = shlex.split(summary["command"])
        except ValueError:
            summary["command_argv"] = [summary["command"]]
    return summary


def read_build_id(path: Path) -> str | None:
    if not path.is_file():
        return None
    if shutil.which("readelf") is None:
        return None
    result = subprocess.run(
        ["readelf", "-n", str(path)],
        capture_output=True,
        text=True,
        check=False,
    )
    if result.returncode != 0:
        return None
    match = BUILD_ID_RE.search(result.stdout)
    return match.group(1) if match else None


def perf_build_ids(perf_data: Path) -> dict[str, str]:
    if not perf_data.is_file() or shutil.which("perf") is None:
        return {}
    result = subprocess.run(
        ["perf", "buildid-list", "-i", str(perf_data)],
        capture_output=True,
        text=True,
        check=False,
    )
    if result.returncode != 0:
        return {}
    build_ids: dict[str, str] = {}
    for line in result.stdout.splitlines():
        parts = line.split(maxsplit=1)
        if len(parts) != 2:
            continue
        build_id, dso = parts
        build_ids[dso.strip()] = build_id.strip()
    return build_ids


def stack_counter(samples: Iterable[list[Frame]], *, mode: str, keep_external: bool) -> Counter[tuple[str, ...]]:
    counts: Counter[tuple[str, ...]] = Counter()
    for sample in samples:
        if mode == "all":
            ids = [frame.id for frame in reversed(sample)]
        elif mode == "local":
            filtered = [frame.id for frame in reversed(sample) if keep_external or frame.local]
            ids = filtered
        elif mode == "binary":
            ids = []
            for frame in reversed(sample):
                if ids and ids[-1] == frame.dso_display:
                    continue
                ids.append(frame.dso_display)
        else:
            raise ValueError(f"unsupported stack mode: {mode}")
        if ids:
            counts[tuple(ids)] += 1
    return counts


def build_node_records(
    frame_records: dict[str, dict[str, Any]],
    counts: Counter[tuple[str, ...]],
) -> dict[str, dict[str, Any]]:
    nodes = {node_id: {**record,
                       "inclusive_samples": 0,
                       "self_samples": 0,
                       "root_samples": 0,
                       "max_depth": 0,
                       "depth_sum": 0}
             for node_id, record in frame_records.items()}
    for stack, sample_count in counts.items():
        for depth, node_id in enumerate(stack):
            node = nodes[node_id]
            node["inclusive_samples"] += sample_count
            node["depth_sum"] += depth * sample_count
            node["max_depth"] = max(node["max_depth"], depth)
            if depth == 0:
                node["root_samples"] += sample_count
            if depth == len(stack) - 1:
                node["self_samples"] += sample_count
    for node in nodes.values():
        inclusive = node["inclusive_samples"]
        node["mean_depth"] = round(node["depth_sum"] / inclusive, 3) if inclusive else 0.0
        node.pop("depth_sum", None)
    return nodes


def build_edge_records(counts: Counter[tuple[str, ...]], nodes: dict[str, dict[str, Any]]) -> list[dict[str, Any]]:
    samples_by_edge: Counter[tuple[str, str]] = Counter()
    stacks_by_edge: Counter[tuple[str, str]] = Counter()
    for stack, sample_count in counts.items():
        for source, target in zip(stack, stack[1:]):
            samples_by_edge[(source, target)] += sample_count
            stacks_by_edge[(source, target)] += 1
    edges = []
    for (source, target), sample_count in sorted(
        samples_by_edge.items(),
        key=lambda item: (-item[1], item[0][0], item[0][1]),
    ):
        source_node = nodes[source]
        target_node = nodes[target]
        source_binary = source_node.get("binary_display", source_node.get("path", source))
        target_binary = target_node.get("binary_display", target_node.get("path", target))
        edges.append({
            "source": source,
            "target": target,
            "samples": sample_count,
            "unique_stacks": stacks_by_edge[(source, target)],
            "cross_binary": source_binary != target_binary,
        })
    return edges


def build_binary_records(
    counts: Counter[tuple[str, ...]],
    binary_metadata: dict[str, dict[str, Any]],
) -> tuple[dict[str, dict[str, Any]], list[dict[str, Any]]]:
    nodes = {
        binary_id: {
            "id": binary_id,
            "label": Path(binary_id).name if "/" in binary_id else binary_id,
            **metadata,
            "inclusive_samples": 0,
            "self_samples": 0,
            "root_samples": 0,
            "max_depth": 0,
            "depth_sum": 0,
        }
        for binary_id, metadata in binary_metadata.items()
    }
    for stack, sample_count in counts.items():
        for depth, binary_id in enumerate(stack):
            node = nodes.setdefault(binary_id, {
                "id": binary_id,
                "label": Path(binary_id).name if "/" in binary_id else binary_id,
                "path": binary_id,
                "origin": "special",
                "local": False,
                "build_id": None,
                "sha256": None,
                "primary_executable": False,
                "inclusive_samples": 0,
                "self_samples": 0,
                "root_samples": 0,
                "max_depth": 0,
                "depth_sum": 0,
            })
            node["inclusive_samples"] += sample_count
            node["depth_sum"] += depth * sample_count
            node["max_depth"] = max(node["max_depth"], depth)
            if depth == 0:
                node["root_samples"] += sample_count
            if depth == len(stack) - 1:
                node["self_samples"] += sample_count
    for node in nodes.values():
        inclusive = node["inclusive_samples"]
        node["mean_depth"] = round(node["depth_sum"] / inclusive, 3) if inclusive else 0.0
        node.pop("depth_sum", None)
    return nodes, build_edge_records(counts, nodes)


def stack_preview(stack: tuple[str, ...], nodes: dict[str, dict[str, Any]]) -> dict[str, Any]:
    return {
        "sample_count": 0,
        "node_ids": list(stack),
        "frames": [
            {
                "id": node_id,
                "symbol": nodes[node_id]["symbol"],
                "binary": nodes[node_id]["binary_display"],
            }
            for node_id in stack
        ],
    }


def summarize_stacks(
    counts: Counter[tuple[str, ...]],
    nodes: dict[str, dict[str, Any]],
    limit: int,
) -> list[dict[str, Any]]:
    items = []
    for stack, sample_count in counts.most_common(limit):
        preview = stack_preview(stack, nodes)
        preview["sample_count"] = sample_count
        items.append(preview)
    return items


def collect_binary_metadata(
    root: Path,
    summary: dict[str, Any],
    samples: Iterable[list[Frame]],
    perf_data: Path | None,
) -> dict[str, dict[str, Any]]:
    primary_binary: str | None = None
    if summary.get("command_argv"):
        candidate = summary["command_argv"][0]
        display, resolved = normalize_existing_path(root, candidate)
        primary_binary = display if resolved else candidate
    build_ids = perf_build_ids(perf_data) if perf_data else {}
    binaries: dict[str, dict[str, Any]] = {}
    for sample in samples:
        for frame in sample:
            if frame.dso_display in binaries:
                continue
            resolved = Path(frame.dso) if frame.dso and not frame.dso.startswith("[") else None
            sha = sha256_file(resolved) if resolved and resolved.is_file() else None
            binaries[frame.dso_display] = {
                "path": frame.dso_display,
                "origin": frame.origin,
                "local": frame.local,
                "build_id": build_ids.get(frame.dso) or (read_build_id(resolved) if resolved else None),
                "sha256": sha,
                "primary_executable": frame.dso_display == primary_binary,
            }
    return binaries


def hottest_node_list(
    nodes: dict[str, dict[str, Any]],
    metric: str,
    limit: int,
) -> list[dict[str, Any]]:
    ordered = sorted(
        nodes.values(),
        key=lambda item: (-item[metric], item.get("binary_display", item["id"]), item.get("symbol", item["id"])),
    )[:limit]
    return [
        {
            "id": item["id"],
            "symbol": item.get("symbol", item["id"]),
            "binary": item.get("binary_display", item["id"]),
            metric: item[metric],
        }
        for item in ordered
    ]


def build_artifact(
    root: Path,
    output_dir: Path,
    capture_dir: Path,
    perf_script: Path,
    summary_path: Path,
    args: argparse.Namespace,
) -> dict[str, Any]:
    capture_summary = parse_summary(summary_path)
    samples = parse_perf_script(root, perf_script)
    if not samples:
        raise RuntimeError(f"no stack samples were parsed from {perf_script}")

    frame_records: dict[str, dict[str, Any]] = {}
    for sample in samples:
        for frame in sample:
            frame_records.setdefault(frame.id, {
                "id": frame.id,
                "symbol": frame.symbol,
                "binary": frame.dso,
                "binary_display": frame.dso_display,
                "origin": frame.origin,
                "local": frame.local,
                "ip": frame.ip,
                "symbol_offset": frame.symbol_offset,
            })

    all_counts = stack_counter(samples, mode="all", keep_external=args.keep_external)
    local_counts = stack_counter(samples, mode="local", keep_external=args.keep_external)
    binary_counts = stack_counter(samples, mode="binary", keep_external=args.keep_external)

    nodes = build_node_records(frame_records, all_counts)
    edges = build_edge_records(all_counts, nodes)
    local_edges = build_edge_records(local_counts, nodes)
    perf_data = capture_dir / "perf.data"
    binary_metadata = collect_binary_metadata(root, capture_summary, samples, perf_data if perf_data.is_file() else None)
    for node in nodes.values():
        node["primary_executable"] = binary_metadata.get(node["binary_display"], {}).get("primary_executable", False)
    binary_nodes, binary_edges = build_binary_records(binary_counts, binary_metadata)

    total_samples = sum(all_counts.values())
    unique_stacks = len(all_counts)
    max_stack_depth = max((len(stack) for stack in all_counts), default=0)
    for node in nodes.values():
        node["sample_percent"] = round(100.0 * node["inclusive_samples"] / total_samples, 3) if total_samples else 0.0
        node["self_percent"] = round(100.0 * node["self_samples"] / total_samples, 3) if total_samples else 0.0
    for node in binary_nodes.values():
        node["sample_percent"] = round(100.0 * node["inclusive_samples"] / total_samples, 3) if total_samples else 0.0
        node["self_percent"] = round(100.0 * node["self_samples"] / total_samples, 3) if total_samples else 0.0

    git_dirty, git_dirty_entries, dirty_fingerprint = git_dirty_summary(root, excluded_paths=(output_dir,))
    top_stacks = summarize_stacks(all_counts, nodes, args.top_stacks)
    local_top_stacks = summarize_stacks(local_counts, nodes, args.top_stacks)
    local_node_count = sum(1 for node in nodes.values() if node["local"])

    return {
        "schema": SCHEMA,
        "generated_at": dt.datetime.now(dt.timezone.utc).isoformat(),
        "freshness": {
            "generator_version": GENERATOR_VERSION,
            "generator_sha256": sha256_file(Path(__file__).resolve()),
            "git_commit": git_commit(root),
            "git_dirty": git_dirty,
            "git_dirty_entries": git_dirty_entries,
            "dirty_state_fingerprint": dirty_fingerprint,
        },
        "capture": {
            "directory": display_path(root, capture_dir),
            "perf_script": {
                "path": display_path(root, perf_script),
                "sha256": sha256_file(perf_script),
            },
            "summary": {
                "path": display_path(root, summary_path),
                "sha256": sha256_file(summary_path),
            },
            "perf_data": {
                "path": display_path(root, perf_data) if perf_data.is_file() else None,
                "sha256": sha256_file(perf_data) if perf_data.is_file() else None,
            },
            "mode": capture_summary.get("mode"),
            "event": capture_summary.get("event"),
            "frequency_hz": int(capture_summary.get("frequency_hz", args.freq) or args.freq),
            "call_graph": capture_summary.get("call_graph", args.call_graph),
            "duration_sec": int(capture_summary.get("duration_sec", args.duration) or args.duration),
            "pid": capture_summary.get("pid"),
            "command": capture_summary.get("command"),
            "primary_binary": next((item["path"] for item in binary_metadata.values() if item["primary_executable"]), None),
            "binaries": sorted(binary_metadata.values(), key=lambda item: item["path"]),
        },
        "summary": {
            "samples": total_samples,
            "unique_stacks": unique_stacks,
            "max_stack_depth": max_stack_depth,
            "frames": len(nodes),
            "local_frames": local_node_count,
            "binaries": len(binary_nodes),
            "edges": len(edges),
            "local_edges": len(local_edges),
            "binary_edges": len(binary_edges),
            "cross_binary_edges": sum(1 for edge in binary_edges if edge["cross_binary"]),
            "external_only_stacks": sum(
                count for stack, count in all_counts.items()
                if not any(nodes[node_id]["local"] for node_id in stack)
            ),
        },
        "nodes": sorted(nodes.values(), key=lambda item: (-item["inclusive_samples"], item["id"])),
        "edges": edges,
        "local_edges": local_edges,
        "binary_nodes": sorted(binary_nodes.values(), key=lambda item: (-item["inclusive_samples"], item["id"])),
        "binary_edges": binary_edges,
        "top_stacks": top_stacks,
        "local_top_stacks": local_top_stacks,
        "findings": {
            "cross_binary_edges": [edge for edge in binary_edges if edge["cross_binary"]][:25],
            "hot_roots": hottest_node_list(nodes, "root_samples", 25),
            "hot_self": hottest_node_list(nodes, "self_samples", 25),
            "hot_local": hottest_node_list(
                {node_id: node for node_id, node in nodes.items() if node["local"]},
                "inclusive_samples",
                25,
            ),
        },
        "notes": {
            "sampling_limitations": (
                "This artifact is sample-based. It shows weighted call relationships observed by perf, "
                "not an exhaustive entry/exit trace of every function call."
            )
        },
    }


def render_markdown(index: dict[str, Any]) -> str:
    summary = index["summary"]
    capture = index["capture"]
    freshness = index["freshness"]
    lines = [
        "# Generated Runtime Hierarchy",
        "",
        "> Generated by `scripts/generate_runtime_hierarchy.py`; do not edit by hand.",
        "> `runtime_hierarchy.json` is the canonical sampled runtime artifact.",
        "> Run `python3 scripts/serve_runtime_hierarchy.py` for the interactive local viewer.",
        "",
        f"Generated: `{index['generated_at']}`  ",
        f"Samples: **{summary['samples']:,}**, unique stacks: **{summary['unique_stacks']:,}**, "
        f"frames: **{summary['frames']:,}**, binaries: **{summary['binaries']:,}**",
        "",
        "## Artifact provenance",
        "",
        "| Input | Recorded value |",
        "|---|---|",
        f"| Generator | `{freshness['generator_version']}` / `{freshness['generator_sha256']}` |",
        f"| Git commit | `{freshness['git_commit'] or '-'}` |",
        f"| Workspace dirty | `{freshness['git_dirty']}` ({freshness['git_dirty_entries']} entries) |",
        f"| Dirty-state fingerprint | `{freshness['dirty_state_fingerprint']}` |",
        f"| Capture mode | `{capture['mode'] or '-'}` |",
        f"| Perf event | `{capture['event'] or '-'}` |",
        f"| Call graph | `{capture['call_graph'] or '-'}` |",
        f"| Frequency | `{capture['frequency_hz']}` Hz |",
        f"| Primary binary | `{capture['primary_binary'] or '-'}` |",
        f"| Perf script | `{capture['perf_script']['path']}` / `{capture['perf_script']['sha256'] or '-'}` |",
        f"| Capture summary | `{capture['summary']['path']}` / `{capture['summary']['sha256'] or '-'}` |",
        "",
        "## Runtime graph summary",
        "",
        "| Metric | Count |",
        "|---|---:|",
        f"| Samples | {summary['samples']:,} |",
        f"| Unique stacks | {summary['unique_stacks']:,} |",
        f"| Maximum stack depth | {summary['max_stack_depth']:,} |",
        f"| Function nodes | {summary['frames']:,} |",
        f"| Local function nodes | {summary['local_frames']:,} |",
        f"| Binary nodes | {summary['binaries']:,} |",
        f"| Function edges | {summary['edges']:,} |",
        f"| Local collapsed edges | {summary['local_edges']:,} |",
        f"| Binary edges | {summary['binary_edges']:,} |",
        f"| Cross-binary edges | {summary['cross_binary_edges']:,} |",
        "",
        "## Hottest functions by inclusive samples",
        "",
        "| Function | Binary | Inclusive | Self | Root | Mean depth |",
        "|---|---|---:|---:|---:|---:|",
    ]
    for node in index["nodes"][:25]:
        lines.append(
            f"| `{node['symbol']}` | `{node['binary_display']}` | "
            f"{node['inclusive_samples']:,} | {node['self_samples']:,} | "
            f"{node['root_samples']:,} | {node['mean_depth']:.2f} |"
        )
    lines.extend([
        "",
        "## Hottest caller → callee edges",
        "",
        "| Source | Target | Samples | Unique stacks | Cross binary |",
        "|---|---|---:|---:|---|",
    ])
    node_by_id = {node["id"]: node for node in index["nodes"]}
    for edge in index["edges"][:25]:
        lines.append(
            f"| `{node_by_id[edge['source']]['symbol']}` | `{node_by_id[edge['target']]['symbol']}` | "
            f"{edge['samples']:,} | {edge['unique_stacks']:,} | {edge['cross_binary']} |"
        )
    lines.extend([
        "",
        "## Hottest sampled stacks",
        "",
    ])
    for item in index["top_stacks"][:20]:
        stack_text = " → ".join(
            f"`{frame['symbol']}` ({frame['binary']})" for frame in item["frames"]
        )
        lines.append(f"- {item['sample_count']:,} samples: {stack_text}")
    lines.extend([
        "",
        "## Binary hotspots",
        "",
        "| Binary | Inclusive | Self | Root | Local | Build ID |",
        "|---|---:|---:|---:|---|---|",
    ])
    for node in index["binary_nodes"][:20]:
        lines.append(
            f"| `{node['path']}` | {node['inclusive_samples']:,} | {node['self_samples']:,} | "
            f"{node['root_samples']:,} | {node['local']} | `{node['build_id'] or '-'}` |"
        )
    lines.extend([
        "",
        "## Notes",
        "",
        f"- {index['notes']['sampling_limitations']}",
    ])
    return "\n".join(lines) + "\n"


def viewer_payload(index: dict[str, Any]) -> dict[str, Any]:
    return {
        "schema": VIEWER_SCHEMA,
        "generated_at": index["generated_at"],
        "freshness": index["freshness"],
        "capture": index["capture"],
        "summary": index["summary"],
        "nodes": index["nodes"],
        "edges": index["edges"],
        "local_edges": index["local_edges"],
        "binary_nodes": index["binary_nodes"],
        "binary_edges": [
            {
                **edge,
                "source_binary": edge["source"],
                "target_binary": edge["target"],
            }
            for edge in index["binary_edges"]
        ],
        "top_stacks": index["top_stacks"],
        "local_top_stacks": index["local_top_stacks"],
        "findings": index["findings"],
        "notes": index["notes"],
    }


def write_viewer(index: dict[str, Any], output_dir: Path) -> Path:
    path = output_dir / "runtime_hierarchy_graph.json"
    path.write_text(json.dumps(viewer_payload(index), separators=(",", ":")) + "\n", encoding="utf-8")
    asset_dir = Path(__file__).resolve().with_name("runtime_hierarchy_viewer")
    for asset_name in VIEWER_ASSET_NAMES:
        source = asset_dir / asset_name
        if not source.is_file():
            raise RuntimeError(f"runtime hierarchy viewer asset is missing: {source}")
        shutil.copyfile(source, output_dir / asset_name)
    return path


def viewer_output_errors(index: dict[str, Any], output_dir: Path) -> list[str]:
    errors = []
    graph_path = output_dir / "runtime_hierarchy_graph.json"
    try:
        graph_payload = json.loads(graph_path.read_text(encoding="utf-8"))
    except (OSError, json.JSONDecodeError) as error:
        errors.append(f"viewer graph is missing or invalid: {error}")
    else:
        if graph_payload != viewer_payload(index):
            errors.append("viewer graph differs from the canonical artifact")
    asset_dir = Path(__file__).resolve().with_name("runtime_hierarchy_viewer")
    for asset_name in VIEWER_ASSET_NAMES:
        generated = output_dir / asset_name
        source = asset_dir / asset_name
        try:
            if generated.read_bytes() != source.read_bytes():
                errors.append(f"viewer asset differs from its source: {asset_name}")
        except OSError as error:
            errors.append(f"viewer asset is missing or unreadable: {asset_name}: {error}")
    return errors


def output_errors(index: dict[str, Any], output_dir: Path) -> list[str]:
    errors = []
    json_path = output_dir / "runtime_hierarchy.json"
    markdown_path = output_dir / "runtime_hierarchy.md"
    try:
        json_payload = json.loads(json_path.read_text(encoding="utf-8"))
    except (OSError, json.JSONDecodeError) as error:
        errors.append(f"runtime_hierarchy.json is missing or invalid: {error}")
    else:
        if json_payload != index:
            errors.append("runtime_hierarchy.json differs from the canonical artifact")
    try:
        markdown_text = markdown_path.read_text(encoding="utf-8")
    except OSError as error:
        errors.append(f"runtime_hierarchy.md is missing or unreadable: {error}")
    else:
        if markdown_text != render_markdown(index):
            errors.append("runtime_hierarchy.md differs from the canonical artifact")
    errors.extend(viewer_output_errors(index, output_dir))
    return errors


def resolve_capture(args: argparse.Namespace, root: Path, output_dir: Path) -> tuple[Path, Path, Path]:
    if args.input_dir is not None:
        input_dir = args.input_dir if args.input_dir.is_absolute() else (root / args.input_dir)
        capture_dir = output_dir / "capture"
        capture_dir.mkdir(parents=True, exist_ok=True)
        for name in ("summary.txt", "perf-script.txt", "llm-collapsed-stacks.txt", "llm-callstacks.txt"):
            source = input_dir / name
            if source.is_file():
                target = capture_dir / name
                if source.resolve() != target.resolve():
                    shutil.copyfile(source, target)
        source_perf_data = input_dir / "perf.data"
        if source_perf_data.is_file():
            target_perf_data = capture_dir / "perf.data"
            if source_perf_data.resolve() != target_perf_data.resolve() and not target_perf_data.exists():
                shutil.copyfile(source_perf_data, target_perf_data)
        return capture_dir, capture_dir / "perf-script.txt", capture_dir / "summary.txt"

    capture_dir = output_dir / "capture"
    if args.check_current:
        perf_script = capture_dir / "perf-script.txt"
        summary_path = capture_dir / "summary.txt"
        if perf_script.is_file() and summary_path.is_file():
            return capture_dir, perf_script, summary_path
        raise RuntimeError(
            "--check-current requires an existing capture in output-dir/capture when no --input-dir is provided"
        )
    capture_dir.mkdir(parents=True, exist_ok=True)
    script = Path(__file__).resolve().with_name("capture_callstacks.sh")
    command = [str(script), "--out-dir", str(capture_dir), "--freq", str(args.freq),
               "--call-graph", args.call_graph, "--event", args.event]
    if args.pid is not None:
        command.extend(["--pid", str(args.pid), "--duration", str(args.duration)])
    else:
        command.append("--")
        command.extend(args.command)
    result = subprocess.run(command, cwd=root, check=False)
    if result.returncode != 0:
        raise RuntimeError(f"callstack capture failed with exit code {result.returncode}")
    return capture_dir, capture_dir / "perf-script.txt", capture_dir / "summary.txt"


def main(argv: list[str] | None = None) -> int:
    args = parse_args(argv or sys.argv[1:])
    root = args.root.resolve()
    output_dir = args.output_dir if args.output_dir.is_absolute() else (root / args.output_dir)
    output_dir.mkdir(parents=True, exist_ok=True)
    capture_dir, perf_script, summary_path = resolve_capture(args, root, output_dir)
    if not perf_script.is_file():
        raise SystemExit(f"missing perf-script capture: {perf_script}")
    if not summary_path.is_file():
        raise SystemExit(f"missing capture summary: {summary_path}")
    index = build_artifact(root, output_dir, capture_dir, perf_script, summary_path, args)
    if args.check_current:
        json_path = output_dir / "runtime_hierarchy.json"
        if json_path.is_file():
            try:
                existing = json.loads(json_path.read_text(encoding="utf-8"))
            except (OSError, json.JSONDecodeError):
                existing = None
            if isinstance(existing, dict) and existing.get("schema") == SCHEMA:
                index["generated_at"] = existing.get("generated_at", index["generated_at"])
        errors = output_errors(index, output_dir)
        if errors:
            for error in errors:
                print(error, file=sys.stderr)
            return 4
        print(f"Artifact is current: {output_dir / 'runtime_hierarchy.json'}")
        return 0
    json_path = output_dir / "runtime_hierarchy.json"
    markdown_path = output_dir / "runtime_hierarchy.md"
    json_path.write_text(json.dumps(index, indent=2, sort_keys=False) + "\n", encoding="utf-8")
    markdown_path.write_text(render_markdown(index), encoding="utf-8")
    viewer_path = write_viewer(index, output_dir)
    print(f"Wrote {json_path}")
    print(f"Wrote {markdown_path}")
    print(f"Wrote {viewer_path}")
    print(
        f"Indexed {index['summary']['samples']:,} samples, "
        f"{index['summary']['unique_stacks']:,} unique stacks, "
        f"{index['summary']['frames']:,} function nodes, "
        f"and {index['summary']['edges']:,} edges"
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

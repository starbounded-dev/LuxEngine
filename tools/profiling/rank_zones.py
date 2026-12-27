#!/usr/bin/env python3
"""Rank Tracy zones by self time per frame (play captures) or per load (load captures).

    python tools/profiling/rank_zones.py play --csvexport <exe> run1.tracy run2.tracy run3.tracy
    python tools/profiling/rank_zones.py load --csvexport <exe> run1.tracy run2.tracy run3.tracy

Each trace is also exported to <trace>_total.csv. Values are the median of the runs. Wait zones (idle
threads, present, fences, frame pacing) are listed apart: they are symptoms, not work. Only
instrumented zones appear: time in code without a zone counts as its caller's self time.
"""

import argparse
import array
import collections
import csv
import json
import re
import statistics
import subprocess
import sys
from pathlib import Path

SEP = "\t"
ROOT = Path(__file__).resolve().parents[2].as_posix().lower() + "/"
# One zone per main-loop iteration (Application::Run), used as the frame counter.
FRAME_ZONE = ("Wait", "Application.cpp")
WAIT_PATTERN = re.compile(
	r"^(?:JobSystem|SimulationThread|EditorAssets|RuntimeAssets)::WaitFor|"
	r"^Wait$|BlockUntil|WaitAndSet|RenderThread::Wait|ThreadSignal::Wait|WaitIdle|WaitForFrame|"
	r"LimitFrameRate|Present|AcquireNextImage|RHISwapChain::BeginFrame|RT_BeginFrame|GPUDeletionQueue::Wait|"
	r"RHIQueueTimeline::Wait|WorkerLoop|WorkerThread|Sleep",
)
FIELDS = ("ms", "incl_ms", "total_self_ms", "calls", "total_calls", "mean_us", "p99_us", "max_us")


def short_file(path):
	return path.replace("\\", "/").rsplit("/", 1)[-1]


def repo_path(path):
	path = path.replace("\\", "/")
	return path[len(ROOT):] if path.lower().startswith(ROOT) else path


def is_frame_zone(key):
	return (key[0], short_file(key[1])) == FRAME_ZONE


def export_total(csvexport, trace):
	"""Inclusive time per zone (children counted), from the aggregated export."""
	path = trace.with_name(f"{trace.stem}_total.csv")
	with open(path, "wb") as handle:
		subprocess.run([csvexport, "-s", SEP, str(trace)], stdout=handle, check=True)
	inclusive = collections.Counter()
	with open(path, encoding="utf-8", errors="replace", newline="") as handle:
		reader = csv.reader(handle, delimiter=SEP)
		next(reader)
		for row in reader:
			inclusive[(row[0], repo_path(row[1]), row[2])] += int(row[3])
	return inclusive


def read_events(csvexport, trace, keep_starts):
	"""Self time of every zone event, streamed: {key: (array of ns, thread counts, array of starts)}."""
	zones = {}
	paths = {}
	span = [None, 0]
	proc = subprocess.Popen([csvexport, "-u", "-e", "-s", SEP, str(trace)], stdout=subprocess.PIPE,
							text=True, encoding="utf-8", errors="replace", bufsize=1 << 20)
	next(proc.stdout)
	for line in proc.stdout:
		parts = line.rstrip("\n").split(SEP)
		if len(parts) < 6:
			continue
		source = paths.get(parts[1])
		if source is None:
			source = paths[parts[1]] = repo_path(parts[1])
		key = (parts[0], source, parts[2])
		entry = zones.get(key)
		if entry is None:
			entry = zones[key] = (array.array("q"), collections.Counter(), array.array("q"))
		start, self_ns = int(parts[3]), int(parts[4])
		entry[0].append(self_ns)
		entry[1][parts[5]] += 1
		if keep_starts:
			entry[2].append(start)
		if span[0] is None or start < span[0]:
			span[0] = start
		if start > span[1]:
			span[1] = start
	if proc.wait() != 0:
		sys.exit(f"csvexport failed on {trace}")
	return zones, span


def thread_labels(zones):
	"""Tracy's CSV has thread ids only; name the main and render threads from zones that live there."""
	labels = {}
	for key, (_, threads, _) in zones.items():
		if is_frame_zone(key):
			labels[threads.most_common(1)[0][0]] = "main"
		if key[0] == "Renderer::WaitAndRender":
			labels[threads.most_common(1)[0][0]] = "render"
	return labels


def percentile(sorted_values, fraction):
	return sorted_values[min(len(sorted_values) - 1, int(fraction * (len(sorted_values) - 1) + 0.5))]


def trim_shutdown(zones, trace):
	"""A load ends at the last main-loop iteration; zones that start after it are the editor closing."""
	last = max((max(starts) for key, (_, _, starts) in zones.items() if is_frame_zone(key)), default=None)
	if last is None:
		sys.exit(f"{trace}: no frame zone found")
	kept = {}
	for key, (values, threads, starts) in zones.items():
		inside = array.array("q", (value for value, start in zip(values, starts) if start <= last))
		if inside:
			kept[key] = (inside, threads, starts)
	return kept


def analyse(csvexport, trace, mode):
	inclusive = export_total(csvexport, trace)
	zones, span = read_events(csvexport, trace, mode == "load")
	frames = max((len(values) for key, (values, _, _) in zones.items() if is_frame_zone(key)), default=0)
	if mode == "play" and not frames:
		sys.exit(f"{trace}: no frame zone found")
	labels = thread_labels(zones)
	if mode == "load":
		zones = trim_shutdown(zones, trace)
	divisor = frames if mode == "play" else 1
	rows = {}
	# By thread, self time of the zones that are work rather than waiting, and of the waits.
	busy = collections.Counter()
	waiting = collections.Counter()
	for key, (values, threads, _) in zones.items():
		ordered = sorted(values)
		total = sum(ordered)
		named = collections.Counter()
		for thread, count in threads.items():
			named[labels.get(thread, "other")] += count
		bucket = waiting if WAIT_PATTERN.search(key[0]) else busy
		for label, count in named.items():
			bucket[label] += total * count / len(ordered) / 1e6 / divisor
		rows[key] = {
			"ms": total / 1e6 / divisor,
			# Inclusive time comes from the whole trace, so a load's shutdown is part of it.
			"incl_ms": inclusive.get(key, total) / 1e6 / divisor,
			"total_self_ms": total / 1e6,
			"calls": len(ordered) / divisor,
			"total_calls": len(ordered),
			"mean_us": total / len(ordered) / 1e3,
			"p99_us": percentile(ordered, 0.99) / 1e3,
			"max_us": ordered[-1] / 1e3,
			"thread": "+".join(sorted(named)),
		}
	seconds = (span[1] - span[0]) / 1e9 if span[0] is not None else 0
	summary = {"trace": trace.name, "frames": frames, "seconds": seconds}
	if mode == "play" and seconds:
		frame_ms = seconds / frames * 1000
		summary.update(frame_ms=frame_ms, main_busy_ms=frame_ms - waiting["main"], render_busy_ms=frame_ms - waiting["render"],
					   other_zones_ms=busy["other"])
	return rows, summary


def main():
	parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
	parser.add_argument("mode", choices=["play", "load"])
	parser.add_argument("traces", nargs="+", type=Path)
	parser.add_argument("--csvexport", required=True)
	parser.add_argument("--top", type=int, default=15)
	parser.add_argument("--csv", type=Path, help="write every zone's medians here")
	parser.add_argument("--json", type=Path, help="write per-run frame counts and per-thread busy time here")
	args = parser.parse_args()
	args.csvexport = str(Path(args.csvexport).resolve())

	runs, summaries = [], []
	for trace in args.traces:
		print(f"... reading {trace.name}", file=sys.stderr, flush=True)
		rows, summary = analyse(args.csvexport, trace, args.mode)
		runs.append(rows)
		summaries.append(summary)
		line = f"# {trace.name}: {summary['frames']} frames over {summary['seconds']:.1f} s"
		if "frame_ms" in summary:
			line += (f", {summary['frame_ms']:.2f} ms/frame; busy main {summary['main_busy_ms']:.2f}, "
					 f"render {summary['render_busy_ms']:.2f}, other threads' zones {summary['other_zones_ms']:.2f} ms")
		print(line)
	if args.json:
		args.json.write_text(json.dumps(summaries, indent=1), encoding="utf-8")

	merged = []
	for key in set().union(*runs):
		present = [run[key] for run in runs if key in run]
		entry = {field: statistics.median([run.get(key, {}).get(field, 0) for run in runs]) for field in FIELDS}
		entry["thread"] = present[0]["thread"]
		entry["zone"], entry["file"], entry["line"] = key
		entry["min_ms"] = min(run.get(key, {}).get("ms", 0) for run in runs)
		entry["max_ms"] = max(run.get(key, {}).get("ms", 0) for run in runs)
		merged.append(entry)
	merged.sort(key=lambda entry: entry["ms"], reverse=True)

	if args.csv:
		with open(args.csv, "w", newline="", encoding="utf-8") as handle:
			writer = csv.DictWriter(handle, fieldnames=["zone", "file", "line", "thread", *FIELDS, "min_ms", "max_ms"])
			writer.writeheader()
			writer.writerows(merged)

	unit = "ms/frame" if args.mode == "play" else "ms/load"
	# "Recurring": every frame in play; more than a few times in one load.
	recurring = (lambda entry: entry["calls"] >= 0.99) if args.mode == "play" else (lambda entry: entry["calls"] >= 8)

	def table(title, entries):
		print(f"\n## {title}\n")
		print(f"| # | zone | where | thread | self {unit} (min-max) | calls | mean us | p99 us | max us |")
		print("|---|---|---|---|---|---|---|---|---|")
		for index, entry in enumerate(entries, 1):
			calls = f"{entry['calls']:.1f}" if entry["calls"] < 10 else f"{entry['calls']:.0f}"
			flag = " *" if entry["mean_us"] < 2 and entry["calls"] >= 500 else ""
			print(f"| {index} | {entry['zone']}{flag} | {short_file(entry['file'])}:{entry['line']} | {entry['thread']} | "
				  f"{entry['ms']:.3f} ({entry['min_ms']:.3f}-{entry['max_ms']:.3f}) | {calls} | {entry['mean_us']:.2f} | "
				  f"{entry['p99_us']:.2f} | {entry['max_us']:.1f} |")

	work = [entry for entry in merged if not WAIT_PATTERN.search(entry["zone"])]
	table(f"Top {args.top} recurring work zones", [entry for entry in work if recurring(entry)][:args.top])
	table(f"Top {args.top} work zones of any call count", work[:args.top])
	table("Largest wait zones (excluded above)", [entry for entry in merged if WAIT_PATTERN.search(entry["zone"])][:6])
	print("\n\\* tiny and called very often: its time includes instrumentation cost, confirm with the zone removed.")


if __name__ == "__main__":
	main()

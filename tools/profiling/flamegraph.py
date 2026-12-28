#!/usr/bin/env python3
"""Turn Tracy captures into one self-contained flame graph page (CPU threads and GPU, per frame).

    python tools/profiling/flamegraph.py --csvexport <exe> --out flame.html "Raster=raster.tracy" "Path traced=pt.tracy"

Calls with the same stack are merged, so width is total time per frame, not a timeline.
Use the csvexport built from the same Tracy version that recorded the capture.
"""

import argparse
import collections
import json
import subprocess
import sys
from pathlib import Path

from rank_zones import FRAME_ZONE, SEP, WAIT_PATTERN, short_file


def export(csvexport, trace, flag):
    proc = subprocess.Popen([csvexport, flag, "-s", SEP, str(trace)], stdout=subprocess.PIPE, text=True,
                            encoding="utf-8", errors="replace", bufsize=1 << 20)
    next(proc.stdout, None)
    for line in proc.stdout:
        yield line.rstrip("\n").split(SEP)
    if proc.wait() != 0:
        sys.exit(f"csvexport failed on {trace}")


def tree(events):
    """Nest (start, duration, name, where) events of one thread into {name: [ns, calls, where, children]}."""
    root, stack = {}, []  # stack: (end, children)
    for start, duration, name, where in sorted(events, key=lambda e: (e[0], -e[1])):
        while stack and start >= stack[-1][0]:
            stack.pop()
        children = stack[-1][1] if stack else root
        node = children.get(name)
        if node is None:
            node = children[name] = [0, 0, where, {}]
        node[0] += duration
        node[1] += 1
        stack.append((start + duration, node[3]))
    return root


def pack(children, frames):
    """[name, ms/frame, calls/frame, where, is_wait, children], largest first, slivers dropped."""
    out = []
    for name, (ns, calls, where, inner) in sorted(children.items(), key=lambda item: -item[1][0]):
        ms = ns / 1e6 / frames
        if ms >= 0.002:
            wait = int(bool(WAIT_PATTERN.search(name)))
            out.append([name, round(ms, 4), round(calls / frames, 2), where, wait, pack(inner, frames)])
    return out


def read(csvexport, trace):
    threads = collections.defaultdict(list)
    for name, source, line, start, duration, thread, *_ in export(csvexport, trace, "-u"):
        threads[thread].append((int(start), int(duration), name, f"{short_file(source)}:{line}"))
    gpu = [(int(start), int(duration), name, short_file(source))
           for name, source, start, duration in export(csvexport, trace, "-g")]

    labels, frame_starts = {}, []
    for thread, events in threads.items():
        starts = [e[0] for e in events if (e[2], e[3].split(":")[0]) == FRAME_ZONE]
        if starts:
            labels[thread], frame_starts = "Main thread", starts
        elif any(e[2] == "Renderer::WaitAndRender" for e in events):
            labels[thread] = "Render thread"
    frames = len(frame_starts)
    if frames < 2:
        sys.exit(f"{trace}: no frames found")
    frame_ms = (max(frame_starts) - min(frame_starts)) / 1e6 / (frames - 1)

    views = [["GPU", pack(tree(gpu), frames)]] if gpu else []
    for thread in sorted(threads, key=lambda t: (t not in labels, labels.get(t, ""), -len(threads[t]))):
        packed = pack(tree(threads[thread]), frames)
        if thread in labels or sum(node[1] for node in packed) > 0.05 * frame_ms:
            views.append([labels.get(thread, f"Worker thread {thread}"), packed])
    return {"frames": frames, "frame_ms": round(frame_ms, 3), "views": views}


PAGE = """<!DOCTYPE html>
<meta charset="utf-8">
<title>LuxEngine editor flame graphs</title>
<meta name="viewport" content="width=device-width, initial-scale=1">
<style>
:root{color-scheme:light dark;--bg:#fff;--fg:#1a1a1a;--dim:#666;--line:#ddd}
@media (prefers-color-scheme:dark){:root{--bg:#161616;--fg:#eee;--dim:#999;--line:#333}}
body{margin:0;padding:16px;background:var(--bg);color:var(--fg);font:13px system-ui,sans-serif}
button{font:inherit;margin:0 4px 4px 0;padding:4px 10px;border:1px solid var(--line);border-radius:4px;
  background:none;color:inherit;cursor:pointer}
button[aria-pressed=true]{background:var(--fg);color:var(--bg)}
h2{font-size:14px;margin:20px 0 6px}
.g{position:relative;width:100%;overflow:hidden}
.f{position:absolute;height:17px;line-height:17px;overflow:hidden;white-space:nowrap;box-sizing:border-box;
  border:1px solid var(--bg);border-radius:2px;padding:0 3px;color:#111;font-size:11px;cursor:pointer}
#tip{position:sticky;bottom:0;background:var(--bg);border-top:1px solid var(--line);padding:8px 0;color:var(--dim);
  min-height:2.6em}
</style>
__INTRO__
<div id="modes"></div><p id="head"></p><div id="graphs"></div>
<div id="tip">Hover a bar for details. Click it to zoom, click the top bar to zoom out. Grey bars are waiting, not work.</div>
<script>
const DATA=__DATA__;
const $=id=>document.getElementById(id);
const hue=s=>{let h=0;for(const c of s)h=(h*31+c.charCodeAt(0))>>>0;return `hsl(${h%55+5} 80% ${62+h%14}%)`};
function graph(box,roots,frameMs){
  const draw=focus=>{
    box.textContent="";let depthMax=0;
    const top=focus?[focus]:roots, total=top.reduce((s,n)=>s+n[1],0);
    const place=(n,x,d)=>{
      const w=n[1]/total*100;if(w<0.08)return;depthMax=Math.max(depthMax,d);
      const el=document.createElement("div");el.className="f";
      el.style.cssText=`left:${x}%;width:${w}%;top:${d*17}px;background:${n[4]?"#bbb":hue(n[0])}`;
      el.textContent=`${n[0]} ${n[1].toFixed(2)}`;
      el.onmouseenter=()=>$("tip").textContent=`${n[0]}: ${n[1].toFixed(3)} ms per frame `+
        `(${(n[1]/frameMs*100).toFixed(1)}% of the frame), ${n[2]} calls per frame, ${n[3]}`;
      el.onclick=()=>draw(n===focus?null:n);
      box.appendChild(el);
      let cx=x;for(const c of n[5]){place(c,cx,d+1);cx+=c[1]/total*100}
    };
    let x=0;for(const n of top){place(n,x,0);x+=n[1]/total*100}
    box.style.height=(depthMax+1)*17+"px";
  };
  draw(null);
}
function show(i){
  [...$("modes").children].forEach((b,j)=>b.setAttribute("aria-pressed",i===j));
  const m=DATA[i];
  $("head").textContent=`${m.name}: ${m.frame_ms} ms per frame while captured, ${m.frames} frames`;
  $("graphs").textContent="";
  for(const [title,roots] of m.views){
    const h=document.createElement("h2");
    h.textContent=`${title}: ${roots.reduce((s,n)=>s+n[1],0).toFixed(2)} ms per frame in zones`;
    const box=document.createElement("div");box.className="g";$("graphs").append(h,box);graph(box,roots,m.frame_ms);
  }
}
DATA.forEach((m,i)=>{const b=document.createElement("button");b.textContent=m.name;b.onclick=()=>show(i);$("modes").appendChild(b)});
show(0);
</script>
"""


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("traces", nargs="+", help="Label=path.tracy")
    parser.add_argument("--csvexport", required=True)
    parser.add_argument("--out", type=Path, required=True)
    parser.add_argument("--intro", type=Path, help="HTML put above the graphs")
    args = parser.parse_args()
    data = []
    for item in args.traces:
        name, _, trace = item.partition("=")
        data.append({"name": name, **read(str(Path(args.csvexport).resolve()), Path(trace))})
        print(f"{name}: {data[-1]['frame_ms']} ms/frame, {data[-1]['frames']} frames")
    intro = args.intro.read_text(encoding="utf-8") if args.intro else ""
    payload = json.dumps(data, separators=(",", ":")).replace("</", "<\\/")
    args.out.write_text(PAGE.replace("__INTRO__", intro).replace("__DATA__", payload), encoding="utf-8")


if __name__ == "__main__":
    assert list(tree([(0, 10, "a", ""), (1, 2, "b", ""), (4, 2, "b", ""), (10, 1, "a", "")])["a"][3]) == ["b"]
    main()

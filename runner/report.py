"""Offline report of one recorded benchmark, including incomplete/failed runs."""
import csv
import json
import re
import sys
from pathlib import Path

KV = re.compile(r"([A-Za-z_][\w]*)=([^\s]+)")
RUNS = ("pc", "xbox-cold", "prewarm", "gfx-prewarm", "xbox-warm")

def read(p):
    return p.read_text(encoding="utf-8-sig", errors="replace") if p.is_file() else ""

def val(s):
    if re.fullmatch(r"-?(?:0|[1-9]\d*)", s):
        return int(s)
    if re.fullmatch(r"-?\d+\.\d+(?:ms)?", s):
        return float(s.removesuffix("ms"))
    return s

def fields(s):
    return {k: val(v) for k,v in KV.findall(s)}

def json_file(p):
    return json.loads(read(p)) if p.is_file() else None

def jsonl(p):
    return [json.loads(x) for x in read(p).splitlines() if x.strip()]

def telemetry_fields(body):
    # The telemetry grammar includes named groups (tbl(...), bindless(...)).
    # Keep group prefixes; never let bindless.scans overwrite tbl.scans.
    result = {}
    for group in re.finditer(r"\b([A-Za-z_]\w*)\(([^()]*)\)",body):
        if group.start()>0 and body[group.start()-1]=="=":
            continue
        for key,value in fields(group[2]).items():
            result[f"{group[1]}.{key}"]=val(str(value).rstrip(")]"))
    for key,value in fields(body).items():
        if any(k.endswith("."+key) for k in result):
            continue
        result[key]=val(str(value).rstrip(")]")) if isinstance(value,str) else value
    result["_raw"]=body
    return result

def telemetry(raw):
    sections = {}
    for line in raw.splitlines():
        m = re.match(r"\[pc_compat\]\[([^\]]+)\]\s*(.*)", line)
        if m:
            key, body = m.groups()
            if key in sections:
                prev = sections[key]
                sections[key] = (prev if isinstance(prev, list) else [prev]) + [telemetry_fields(body)]
            else:
                sections[key] = telemetry_fields(body)
        elif line.startswith("calls="):
            sections["uma_buffer_refresh"] = telemetry_fields(line)
    return sections

def run_report(root, name):
    d = root / name
    result = json_file(d/"process-result.json")
    if result is None:
        return {"status":"not_run"}
    logs = sorted(d.glob("*.stdout.txt"))
    raw = "\n".join(read(p) for p in logs)
    verdict_text=read(d/"verdict.txt").strip()
    verdict=int(verdict_text) if verdict_text else result["exit_code"]
    out = {"status":"pass" if verdict == 0 else "fail", "process":result, "verdict":verdict,
           "checks":{}, "bcpack":[], "allocations":[], "captures":[], "errors":[]}
    frames = []
    for line in raw.splitlines():
        if line.startswith("FRAME "):
            try:
                frames.append({"frame":int(line.split()[1]), **fields(line)})
            except (ValueError,IndexError):
                continue
        elif line.startswith(("READY ", "RESULT frames=", "PHASE ", "BVH_CHECK ", "PATTERN_CHECK ", "MEM_ALIAS ", "RESOURCE_MODE ", "DISPLAY_PROBE ")):
            out["checks"][line.split()[0]]=fields(line)
        elif line.startswith("BCPACK "):
            out["bcpack"].append(fields(line))
        elif line.startswith("MEM_ALLOC "):
            out["allocations"].append(fields(line))
        elif line.startswith("CAPTURE "):
            out["captures"].append(fields(line))
        elif line.startswith(("ERROR ", "FAIL ")):
            out["errors"].append(line)
    for p in d.glob("*.stderr.txt"):
        out["errors"].extend(x for x in read(p).splitlines() if x.startswith(("FAIL ","ERROR ")))
    out["recorded_frames"]=len(frames)
    if frames:
        with (d/"frames.csv").open("w",newline="",encoding="utf-8") as f:
            writer=csv.DictWriter(f,fieldnames=list(frames[0]))
            writer.writeheader()
            writer.writerows(frames)
    samples=jsonl(d/"process-memory.jsonl")
    target=result.get("target_pid")
    samples=[s for s in samples if target is not None and s["pid"]==target]
    out["memory"]={"samples":len(samples),"pid":target}
    if samples:
        for key in ("working_set_bytes","private_bytes","virtual_bytes"):
            out["memory"]["peak_"+key]=max(x[key] for x in samples)
        out["memory"]["last_cpu_ms"]=samples[-1]["cpu_ms"]
    out["hooks"]=[]
    for line in read(d/"hook.txt").splitlines():
        parts=line.split(maxsplit=3)
        if len(parts)>=3:
            out["hooks"].append({"event":parts[2],**fields(line)})
    out["audit_csv"]={}
    for p in d.glob("hook.txt.*.csv"):
        with p.open(encoding="utf-8",newline="") as f:
            out["audit_csv"][p.name]=sum(1 for _ in csv.DictReader(f))
    snapshots=jsonl(d/"telemetry-timeline.jsonl")
    out["telemetry_snapshots"]=len(snapshots)
    out["telemetry"]=telemetry(read(d/"telemetry.txt"))
    meta=out["telemetry"].get("telemetry_meta",{})
    out["telemetry_pid_matches"]=None if not meta.get("pid") or not target else meta["pid"]==target
    out["artifacts"]=sorted(p.name for p in d.iterdir() if p.is_file())
    return out

def main():
    root=Path(sys.argv[1])
    scenario=fields(read(root/"scenario.txt"))
    runs={name:run_report(root,name) for name in RUNS}
    image=json_file(root/"image-comparison.json")
    data={"scenario":scenario,"runs":runs,"image_comparison":image}
    (root/"report.json").write_text(json.dumps(data,indent=2)+"\n",encoding="utf-8")
    lines=["# Xbox Voxel Demo — recorded run", "", read(root/"scenario.txt").strip(), "",
           "| Run | Exit | Frames | Median ms | Record ms | Peak private MiB | Telemetry samples |", "|---|---:|---:|---:|---:|---:|---:|"]
    for name,r in runs.items():
        if r["status"]=="not_run":
            lines.append(f"| {name} | not run | — | — | — | — | — |")
            continue
        check=r["checks"].get("RESULT",{})
        peak=r["memory"].get("peak_private_bytes")
        mem=f"{peak/1048576:.1f}" if peak is not None else "—"
        lines.append(f"| {name} | {r['verdict']} | {r['recorded_frames']} | {check.get('median_ms','—')} | {check.get('record_avg_ms','—')} | {mem} | {r['telemetry_snapshots']} |")
    lines+=["","## Correctness and diagnostics"]
    for name,r in runs.items():
        if r["status"]=="not_run":continue
        lines+=["",f"### {name}"]
        for k in ("BVH_CHECK","PATTERN_CHECK","DISPLAY_PROBE"):
            if k in r["checks"]:lines.append(f"- {k}: {r['checks'][k]}")
        for h in r["hooks"]:lines.append(f"- Hook: {h['event']} { {k:v for k,v in h.items() if k not in ('event','qpc','freq')} }")
        for e in r["errors"]:lines.append(f"- {e}")
        if r["telemetry"]:
            lines.append(f"- Runtime telemetry captured; PID match: {r['telemetry_pid_matches']}.")
            for section in ("phase_profile","compute_subphase","uma_buffer_refresh","vram_snapshot"):
                if section in r["telemetry"]:
                    fields_out={k:v for k,v in r["telemetry"][section].items() if k!="_raw"}
                    lines.append(f"- {section}: {fields_out}")
        else:lines.append("- No runtime telemetry snapshot; not interpreted as zero activity.")
    if image:lines+=["","## Final image comparison","",json.dumps(image,indent=2)]
    lines+=["","Memory values are sampled title process counters (after PID discovery), not physical Xbox memory or total GPU residency. Capture frames are excluded from the demo timing sample. A missing image or telemetry record is not a passing check.",""]
    (root/"report.md").write_text("\n".join(lines),encoding="utf-8")
    print(f"REPORT {root/'report.md'}")
    return 0

if __name__=="__main__":
    sys.exit(main())

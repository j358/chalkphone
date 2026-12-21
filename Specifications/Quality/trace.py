#!/usr/bin/env python3
"""Light traceability checker for ChalkPhone (stdlib only).

Usage:
  python Specifications/Quality/trace.py --check            # exit 1 on FAIL findings
  python Specifications/Quality/trace.py --generate-trace   # also write Specifications/TRACE.md

Checks (see Specifications/Quality/README.md):
  A  every **[FR-XXX-NNN]** tag in Specifications/ resolves to FR-registry.json
  B  every non-withdrawn FR is tagged in its `domain` file
  C  every DS `design` file exists; FR.design[] and DS.frs[] agree both ways
  D  every // Verifies: / // Tests: annotation names a real DS and real FRs
  E  every implemented FR has at least one source or test annotation
  W  (warn) an annotation cites an FR that its DS item does not list
"""

import argparse
import datetime
import json
import re
import sys
from collections import defaultdict
from pathlib import Path

REPO = Path(__file__).resolve().parents[2]
SPEC = REPO / "Specifications"
FR_REGISTRY = SPEC / "Requirements" / "FR-registry.json"
DS_REGISTRY = SPEC / "Design" / "DS-registry.json"
TRACE_OUT = SPEC / "TRACE.md"
SCAN_DIRS = [REPO / "Source", REPO / "Tests"]
SCAN_SKIP = {"build", "managed_components", "node_modules", "target", "dist", ".git"}
SCAN_EXT = {".c", ".h", ".rs", ".ts", ".tsx", ".js", ".sql", ".sh", ".py", ".conf", ".yml", ".yaml", ".ini"}

STATUSES = {"specified", "partial", "implemented", "withdrawn"}
DS_STATUSES = {"stub", "specified", "partial", "implemented"}
DOMAIN_NAMES = {
    "FR-CAL": "Calling",
    "FR-PHN": "Phone Device",
    "FR-MGT": "Management",
    "FR-SEC": "Security and Privacy",
    "FR-OPS": "Operations",
}

TAG = re.compile(r"\*\*\[(FR-[A-Z]{3}-\d{3})\]\*\*")
# // (C, Rust, TS), # (shell, Python, YAML), ; (Asterisk conf, ini), -- (SQL)
ANNOT = re.compile(r"(?://|#|;|--)\s*(Verifies|Tests):\s*(DS-[A-Z]{3}-\d{3})(?:\s*\([^)]*\))?\s*\[([^\]]+)\]")
FR_ID = re.compile(r"FR-[A-Z]{3}-\d{3}")


def load(path):
    return json.loads(path.read_text(encoding="utf-8"))


def scan_annotations():
    """Return a list of (kind, ds, [frs], path, line)."""
    found = []
    for base in SCAN_DIRS:
        if not base.exists():
            continue
        for p in base.rglob("*"):
            if not p.is_file() or p.suffix not in SCAN_EXT or SCAN_SKIP & set(p.parts):
                continue
            try:
                text = p.read_text(encoding="utf-8", errors="replace")
            except OSError:
                continue
            for n, line in enumerate(text.splitlines(), 1):
                m = ANNOT.search(line)
                if m:
                    found.append((m.group(1), m.group(2), FR_ID.findall(m.group(3)), p.relative_to(REPO), n))
    return found


def check(frs, dss, annots):
    fails, warns = [], []

    # A: tags resolve
    tagged = defaultdict(set)  # FR -> files tagging it
    for md in SPEC.rglob("*.md"):
        if "_template" in md.parts or md == TRACE_OUT:
            continue
        for fid in TAG.findall(md.read_text(encoding="utf-8")):
            tagged[fid].add(md.relative_to(SPEC / "Requirements").as_posix() if (SPEC / "Requirements") in md.parents else md.as_posix())
            if fid not in frs:
                fails.append(f"A: tag {fid} in {md.relative_to(REPO)} is not in FR-registry.json")

    for fid, fr in frs.items():
        if fr.get("status") not in STATUSES:
            fails.append(f"{fid}: status '{fr.get('status')}' not one of {sorted(STATUSES)}")
        # B: tagged in its domain file
        if fr.get("status") != "withdrawn" and fr["domain"] not in tagged.get(fid, set()):
            fails.append(f"B: {fid} has no **[{fid}]** tag in Requirements/{fr['domain']}")
        # C: FR.design -> DS
        for ds in fr.get("design", []):
            if ds not in dss:
                fails.append(f"C: {fid}.design lists unknown {ds}")
            elif fid not in dss[ds]["frs"]:
                fails.append(f"C: {fid}.design lists {ds}, but {ds}.frs does not list {fid}")

    for ds, item in dss.items():
        if item.get("status") not in DS_STATUSES:
            fails.append(f"{ds}: status '{item.get('status')}' not one of {sorted(DS_STATUSES)}")
        if not (SPEC / "Design" / item["design"]).exists():
            fails.append(f"C: {ds}.design file Design/{item['design']} does not exist")
        for fid in item["frs"]:
            if fid not in frs:
                fails.append(f"C: {ds}.frs lists unknown {fid}")
            elif ds not in frs[fid].get("design", []):
                fails.append(f"C: {ds}.frs lists {fid}, but {fid}.design does not list {ds}")

    # D / W: annotations
    for kind, ds, cited, path, line in annots:
        where = f"{path.as_posix()}:{line}"
        if ds not in dss:
            fails.append(f"D: {kind}: {ds} at {where} is not in DS-registry.json")
        for fid in cited:
            if fid not in frs:
                fails.append(f"D: {kind}: {fid} at {where} is not in FR-registry.json")
            elif ds in dss and fid not in dss[ds]["frs"]:
                warns.append(f"W: {where} cites {fid} under {ds}, which does not list it")

    # E: implemented FRs are annotated
    annotated = {fid for _, _, cited, _, _ in annots for fid in cited}
    for fid, fr in frs.items():
        if fr.get("status") == "implemented" and fid not in annotated:
            fails.append(f"E: {fid} is implemented but has no // Verifies: or // Tests: annotation")

    return fails, warns


def link(path_from_repo):
    return f"[{Path(path_from_repo).name}](../{Path(path_from_repo).as_posix()})"


def generate(frs, dss, annots, fails, warns):
    verifies, tests = defaultdict(list), defaultdict(list)
    for kind, ds, cited, path, line in annots:
        for fid in cited:
            (verifies if kind == "Verifies" else tests)[fid].append((path, line))

    def chain(fid, fr):
        has = [bool(fr["architecture"]), bool(fr["design"]), bool(verifies[fid]), bool(tests[fid])]
        return "Complete" if all(has) else ("None" if not any(has[1:]) else "Partial")

    now = datetime.datetime.now().strftime("%Y-%m-%d %H:%M")
    live = {k: v for k, v in frs.items() if v["status"] != "withdrawn"}
    by_status = defaultdict(int)
    for fr in live.values():
        by_status[fr["status"]] += 1
    out = [
        "# TRACE.md",
        "",
        f"_Auto-generated by `python Specifications/Quality/trace.py --generate-trace` on {now}. Do not edit._",
        "",
        "## Overview",
        "",
        "| Metric | Count |",
        "|---|---|",
        f"| FRs (excluding withdrawn) | {len(live)} |",
    ]
    out += [f"| — {s} | {by_status[s]} |" for s in ("specified", "partial", "implemented")]
    out += [
        f"| FRs with a design item | {sum(1 for v in live.values() if v['design'])} |",
        f"| FRs with a `Verifies:` annotation | {sum(1 for k in live if verifies[k])} |",
        f"| FRs with a `Tests:` annotation | {sum(1 for k in live if tests[k])} |",
        f"| Design items | {len(dss)} |",
        f"| Source annotations | {len(annots)} |",
        f"| Check result | {'FAIL (' + str(len(fails)) + ')' if fails else 'PASS'}, {len(warns)} warnings |",
        "",
        "## Coverage by Domain",
        "",
        "| Domain | FRs | Implemented | With design | Verified in source | Tested |",
        "|---|---|---|---|---|---|",
    ]
    groups = defaultdict(list)
    for k in live:
        groups[k[:6]].append(k)
    for prefix in sorted(groups):
        ks = groups[prefix]
        out.append(
            f"| {DOMAIN_NAMES.get(prefix, prefix)} | {len(ks)} | {sum(live[k]['status'] == 'implemented' for k in ks)} | "
            f"{sum(bool(live[k]['design']) for k in ks)} | {sum(bool(verifies[k]) for k in ks)} | {sum(bool(tests[k]) for k in ks)} |"
        )
    comps = defaultdict(list)
    for k, fr in live.items():
        for c in fr["architecture"]:
            comps[c].append(k)
    out += ["", "## Coverage by Component", "", "| Component | FRs | Implemented | Verified in source |", "|---|---|---|---|"]
    for c in sorted(comps):
        ks = comps[c]
        out.append(f"| {c} | {len(ks)} | {sum(live[k]['status'] == 'implemented' for k in ks)} | {sum(bool(verifies[k]) for k in ks)} |")
    out += ["", "## Design Items", "", "| DS | Label | Status | Design doc | FRs |", "|---|---|---|---|---|"]
    for ds, item in sorted(dss.items()):
        out.append(f"| {ds} | {item['label']} | {item['status']} | [{item['design']}](Design/{item['design']}) | {len(item['frs'])} |")
    out += ["", "## Detailed Traces", "", "| FR | Label | Status | Components | Design | Source | Tests | Chain |", "|---|---|---|---|---|---|---|---|"]
    for k, fr in sorted(live.items()):
        src = ", ".join(sorted({link(p) for p, _ in verifies[k]})) or "—"
        tst = ", ".join(sorted({link(p) for p, _ in tests[k]})) or "—"
        out.append(
            f"| [{k}](Requirements/{fr['domain']}) | {fr['label']} | {fr['status']} | {', '.join(fr['architecture'])} | "
            f"{', '.join(fr['design']) or '—'} | {src} | {tst} | {chain(k, fr)} |"
        )
    gaps = [k for k, fr in sorted(live.items()) if fr["status"] == "implemented" and not tests[k]]
    out += ["", "## Gap List: Implemented FRs Without Tests", ""]
    out += [f"- {k} ({live[k]['label']}): {live[k]['title']}" for k in gaps] or ["None."]
    if fails or warns:
        out += ["", "## Check Findings", ""] + [f"- {x}" for x in fails + warns]
    TRACE_OUT.write_text("\n".join(out) + "\n", encoding="utf-8", newline="\n")


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--check", action="store_true", help="run checks; exit 1 on any FAIL")
    ap.add_argument("--generate-trace", action="store_true", help="write Specifications/TRACE.md")
    args = ap.parse_args()
    if not (args.check or args.generate_trace):
        ap.print_help()
        return 2

    frs, dss = load(FR_REGISTRY), load(DS_REGISTRY)
    annots = scan_annotations()
    fails, warns = check(frs, dss, annots)
    for w in warns:
        print("WARN", w)
    for f in fails:
        print("FAIL", f)
    print(f"{len(frs)} FRs, {len(dss)} DS items, {len(annots)} annotations: {len(fails)} FAIL, {len(warns)} WARN")
    if args.generate_trace:
        generate(frs, dss, annots, fails, warns)
        print(f"Wrote {TRACE_OUT.relative_to(REPO)}")
    return 1 if (args.check and fails) else 0


if __name__ == "__main__":
    sys.exit(main())

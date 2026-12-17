#!/usr/bin/env python3
"""
Inspect a local Siril SPCC sensor/filter/white-reference equipment database
(https://gitlab.com/free-astro/siril-spcc-database, GPLv3).

Dataset Attribution:
  Produced and maintained by the Siril team (https://siril.org) and community
  contributors as open-source FOSS datasets (GPLv3).

Examples:
  ./tools/siril_spcc_inspect.py /path/to/SirilData/spcc_database --summary
  ./tools/siril_spcc_inspect.py /path/to/SirilData/spcc_database --list osc_sensors
  ./tools/siril_spcc_inspect.py /path/to/SirilData/spcc_database --search IMX571
"""

import argparse
import json
import sys
from pathlib import Path


UNIT_SCALE_TO_NM = {
    "nm": 1.0,
    "nanometer": 1.0,
    "nanometers": 1.0,
    "angstrom": 0.1,
    "angstroms": 0.1,
    "micrometer": 1000.0,
    "micrometers": 1000.0,
    "micrometre": 1000.0,
    "micrometres": 1000.0,
    "um": 1000.0,
    "m": 1e9,
}


def load_spcc_entries(db_dir: Path) -> list[dict]:
    entries = []
    for path in sorted(db_dir.rglob("*.json")):
        if path.name.lower() == "spcc-database-schema.json" or path.name.startswith("."):
            continue
        if any(part in (".git", ".gitlab", "utils") for part in path.parts):
            continue
        try:
            data = json.loads(path.read_text(encoding="utf-8"))
        except Exception:
            continue
        items = data if isinstance(data, list) else ([data] if isinstance(data, dict) else [])
        for obj in items:
            if not isinstance(obj, dict) or "type" not in obj:
                continue
            wl_obj = obj.get("wavelength", {})
            val_obj = obj.get("values", {})
            wl_raw = wl_obj.get("value", [])
            val_raw = val_obj.get("value", [])
            if len(wl_raw) < 2 or len(wl_raw) != len(val_raw):
                continue
            scale = UNIT_SCALE_TO_NM.get(str(wl_obj.get("units", "nm")).strip().lower(), 1.0)
            vrange = float(val_obj.get("range", 1.0) or 1.0)
            if vrange <= 0:
                vrange = 1.0
            pts = sorted((float(w) * scale, max(0.0, float(v) / vrange)) for w, v in zip(wl_raw, val_raw))
            wls = [p[0] for p in pts]
            vals = [p[1] for p in pts]

            # Effective wavelength (trapezoidal)
            num = 0.0
            den = 0.0
            for i in range(1, len(wls)):
                dw = wls[i] - wls[i - 1]
                num += 0.5 * (wls[i - 1] * vals[i - 1] + wls[i] * vals[i]) * dw
                den += 0.5 * (vals[i - 1] + vals[i]) * dw
            eff_wl = num / den if den > 1e-18 else 0.0

            entries.append({
                "file": str(path.relative_to(db_dir)),
                "type": str(obj.get("type", "")).upper(),
                "model": str(obj.get("model", "")),
                "name": str(obj.get("name", "")),
                "channel": str(obj.get("channel", "")).upper(),
                "manufacturer": str(obj.get("manufacturer", "")),
                "quality": int(obj.get("dataQualityMarker", 0) or 0),
                "is_dslr": bool(obj.get("is_dslr", False)),
                "source": str(obj.get("dataSource", "")),
                "min_nm": wls[0],
                "max_nm": wls[-1],
                "eff_nm": eff_wl,
                "peak": max(vals),
                "samples": len(wls),
            })
    return entries


def main() -> int:
    parser = argparse.ArgumentParser(
        description="Inspect Siril SPCC equipment database JSON curves (Siril FOSS dataset, GPLv3)."
    )
    parser.add_argument("db_dir", type=Path, help="Path to local siril-spcc-database directory")
    parser.add_argument("--summary", action="store_true", help="Print category counts (default if no other flag)")
    parser.add_argument(
        "--list",
        choices=["osc_sensors", "mono_sensors", "osc_filters", "osc_lpfs", "mono_filters", "wb_refs"],
        help="List all entries in a category",
    )
    parser.add_argument("--search", type=str, help="Case-insensitive search across model, name, and manufacturer")
    args = parser.parse_args()

    if not args.db_dir.is_dir():
        print(f"Error: directory not found: {args.db_dir}", file=sys.stderr)
        return 1

    entries = load_spcc_entries(args.db_dir)
    if not entries:
        print(f"No valid Siril SPCC JSON entries found in {args.db_dir}", file=sys.stderr)
        return 1

    if args.list:
        type_map = {
            "osc_sensors": "OSC_SENSOR",
            "mono_sensors": "MONO_SENSOR",
            "osc_filters": "OSC_FILTER",
            "osc_lpfs": "OSC_LPF",
            "mono_filters": "MONO_FILTER",
            "wb_refs": "WB_REF",
        }
        want = type_map[args.list]
        filtered = [e for e in entries if e["type"] == want]
        for e in filtered:
            ch = f" [{e['channel']}]" if e["channel"] else ""
            print(
                f"{e['model']} | {e['name']}{ch} | "
                f"{e['min_nm']:.0f}-{e['max_nm']:.0f} nm (eff {e['eff_nm']:.1f} nm, peak {e['peak']:.2f}) | Q{e['quality']}"
            )
        print(f"\nTotal {args.list}: {len(filtered)} curves")
        return 0

    if args.search:
        needle = args.search.lower()
        hits = [
            e for e in entries
            if needle in e["model"].lower() or needle in e["name"].lower() or needle in e["manufacturer"].lower()
        ]
        for e in hits:
            ch = f" [{e['channel']}]" if e["channel"] else ""
            print(
                f"[{e['type']}] {e['model']} / {e['name']}{ch} ({e['manufacturer']})\n"
                f"    Range: {e['min_nm']:.1f}-{e['max_nm']:.1f} nm | Eff: {e['eff_nm']:.1f} nm | "
                f"Peak: {e['peak']:.3f} | Samples: {e['samples']} | Quality: {e['quality']}/5\n"
                f"    File: {e['file']} | Source: {e['source']}"
            )
        print(f"\nMatches: {len(hits)}")
        return 0

    # Summary
    counts = {}
    osc_models = set()
    mono_filter_models = set()
    for e in entries:
        counts[e["type"]] = counts.get(e["type"], 0) + 1
        if e["type"] == "OSC_SENSOR":
            osc_models.add(e["model"])
        elif e["type"] == "MONO_FILTER":
            mono_filter_models.add(e["model"])

    print(f"Siril SPCC Equipment Database: {args.db_dir}")
    print("Attribution: Siril team (https://siril.org) & community contributors (GPLv3)")
    print(f"  OSC Sensors:    {len(osc_models)} models ({counts.get('OSC_SENSOR', 0)} R/G/B curves)")
    print(f"  Mono Sensors:   {counts.get('MONO_SENSOR', 0)} curves")
    print(f"  OSC Filters:    {counts.get('OSC_FILTER', 0)} curves")
    print(f"  OSC LPFs:       {counts.get('OSC_LPF', 0)} curves")
    print(f"  Mono Filters:   {counts.get('MONO_FILTER', 0)} curves ({len(mono_filter_models)} filter sets)")
    print(f"  White Refs:     {counts.get('WB_REF', 0)} SEDs")
    print(f"  Total Curves:   {len(entries)}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

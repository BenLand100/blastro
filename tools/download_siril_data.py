#!/usr/bin/env python3
"""
Download and install open-source Siril Gaia DR3 catalogs and SPCC database
for local offline astrometry and Spectrophotometric Color Calibration (SPCC).

Datasets (all GPLv3 packaging / ESA Gaia DR3 open data):
  - astrometry:    Siril Gaia DR3 Astrometry Catalogue (Zenodo 14692304)
  - spcc-catalog:  Siril Gaia DR3 Spectrophotometric XP Catalogue (Zenodo 14697692)
  - spcc-database: Siril SPCC Sensor/Filter/White-Ref JSON DB (GitLab free-astro/siril-spcc-database)

Example:
  ./tools/download_siril_data.py --dest /mnt/raid/media/astro/SirilData --write-config
"""

import argparse
import bz2
import concurrent.futures
import hashlib
import json
import os
import shutil
import sys
import tarfile
import time
import urllib.error
import urllib.request
from pathlib import Path

ZENODO_API_TEMPLATE = "https://zenodo.org/api/records/{record_id}"
ASTROMETRY_ZENODO_ID = "14692304"
SPCC_CATALOG_ZENODO_ID = "14697692"
SPCC_CATALOG_UNCOMPRESSED_ZENODO_ID = "17988559"
SPCC_DB_ARCHIVE_URL = (
    "https://gitlab.com/free-astro/siril-spcc-database/-/archive/main/"
    "siril-spcc-database-main.tar.gz"
)

USER_AGENT = "BLastro-SirilDataDownloader/1.0 (+https://github.com/benland100/blastro)"


def format_bytes(num_bytes: int) -> str:
    value = float(num_bytes)
    for unit in ("B", "KB", "MB", "GB", "TB"):
        if value < 1024.0 or unit == "TB":
            return f"{value:.2f} {unit}"
        value /= 1024.0
    return f"{num_bytes} B"


def http_get_json(url: str, timeout: int = 30) -> dict:
    req = urllib.request.Request(url, headers={"User-Agent": USER_AGENT, "Accept": "application/json"})
    with urllib.request.urlopen(req, timeout=timeout) as resp:
        return json.loads(resp.read().decode("utf-8"))


def fetch_zenodo_files(record_id: str, follow_latest: bool = True) -> tuple[str, list[dict]]:
    """Fetch file manifest from a Zenodo record (optionally resolving latest version)."""
    data = http_get_json(ZENODO_API_TEMPLATE.format(record_id=record_id))
    resolved_id = str(data.get("id", record_id))
    if follow_latest:
        latest_url = data.get("links", {}).get("latest")
        if latest_url and not latest_url.rstrip("/").endswith(f"/{resolved_id}"):
            try:
                latest_data = http_get_json(latest_url)
                if latest_data.get("files"):
                    data = latest_data
                    resolved_id = str(data.get("id", resolved_id))
            except Exception:
                pass
    files = []
    for entry in data.get("files", []):
        key = entry.get("key") or entry.get("filename")
        url = entry.get("links", {}).get("self") or entry.get("links", {}).get("download")
        size = int(entry.get("size", 0))
        checksum = entry.get("checksum", "")
        md5 = checksum.split(":", 1)[1] if checksum.startswith("md5:") else ""
        if key and url:
            files.append({"name": key, "url": url, "size": size, "md5": md5})
    return resolved_id, files


def md5_file(path: Path) -> str:
    h = hashlib.md5()
    with path.open("rb") as f:
        while True:
            chunk = f.read(1024 * 1024)
            if not chunk:
                break
            h.update(chunk)
    return h.hexdigest()


def download_file_with_retries(
    url: str,
    dest_path: Path,
    expected_md5: str = "",
    expected_size: int = 0,
    max_retries: int = 5,
    timeout: int = 120,
) -> bool:
    """Download URL to dest_path atomically with retries and optional MD5 check."""
    dest_path.parent.mkdir(parents=True, exist_ok=True)

    if dest_path.exists():
        if expected_md5:
            if md5_file(dest_path) == expected_md5:
                return True
        elif expected_size > 0 and dest_path.stat().st_size == expected_size:
            return True
        elif expected_size == 0 and dest_path.stat().st_size > 0:
            return True

    part_path = dest_path.with_name(dest_path.name + ".part")

    for attempt in range(1, max_retries + 1):
        try:
            existing_bytes = part_path.stat().st_size if part_path.exists() else 0
            headers = {"User-Agent": USER_AGENT}
            if existing_bytes > 0:
                headers["Range"] = f"bytes={existing_bytes}-"

            req = urllib.request.Request(url, headers=headers)
            with urllib.request.urlopen(req, timeout=timeout) as resp:
                status = getattr(resp, "status", 200)
                if status == 206 and existing_bytes > 0:
                    mode = "ab"
                else:
                    mode = "wb"
                    existing_bytes = 0

                with part_path.open(mode) as out:
                    while True:
                        chunk = resp.read(1024 * 1024)
                        if not chunk:
                            break
                        out.write(chunk)

            if expected_md5:
                actual_md5 = md5_file(part_path)
                if actual_md5 != expected_md5:
                    part_path.unlink(missing_ok=True)
                    raise ValueError(
                        f"MD5 mismatch for {dest_path.name}: expected {expected_md5}, got {actual_md5}"
                    )

            part_path.replace(dest_path)
            return True
        except urllib.error.HTTPError as e:
            if e.code == 416:
                part_path.unlink(missing_ok=True)
            wait_s = min(60, 2 ** attempt)
            print(
                f"  [retry {attempt}/{max_retries}] HTTP {e.code} on {dest_path.name}; waiting {wait_s}s...",
                file=sys.stderr,
                flush=True,
            )
            time.sleep(wait_s)
        except Exception as e:
            wait_s = min(60, 2 ** attempt)
            print(
                f"  [retry {attempt}/{max_retries}] Error on {dest_path.name}: {e}; waiting {wait_s}s...",
                file=sys.stderr,
                flush=True,
            )
            time.sleep(wait_s)

    return False


def decompress_bz2(src_path: Path, remove_src: bool = True) -> Path:
    """Decompress a .bz2 file atomically to the same directory without the .bz2 suffix."""
    if not src_path.name.endswith(".bz2"):
        return src_path
    out_path = src_path.with_suffix("")
    tmp_path = out_path.with_name(out_path.name + ".tmp")
    with bz2.open(src_path, "rb") as fin, tmp_path.open("wb") as fout:
        shutil.copyfileobj(fin, fout, length=1024 * 1024)
    tmp_path.replace(out_path)
    if remove_src:
        src_path.unlink(missing_ok=True)
    return out_path


def download_zenodo_catalog(
    label: str,
    record_id: str,
    target_dir: Path,
    jobs: int,
    keep_compressed: bool,
    dry_run: bool,
) -> bool:
    print(f"\n=== {label} (Zenodo record {record_id}) ===", flush=True)
    resolved_id, files = fetch_zenodo_files(record_id, follow_latest=True)
    if resolved_id != record_id:
        print(f"Resolved latest Zenodo record ID: {resolved_id}", flush=True)

    # Filter to catalog data files (.dat, .dat.bz2, or README/LICENSE/json metadata)
    total_bytes = sum(f["size"] for f in files)
    print(f"Files: {len(files)}, total download size: {format_bytes(total_bytes)}", flush=True)
    print(f"Target directory: {target_dir}", flush=True)

    if dry_run:
        for f in files[:6]:
            print(f"  - {f['name']} ({format_bytes(f['size'])})")
        if len(files) > 6:
            print(f"  ... and {len(files) - 6} more files")
        return True

    target_dir.mkdir(parents=True, exist_ok=True)

    def process_one(entry: dict) -> tuple[str, bool, str]:
        name = entry["name"]
        final_dat = target_dir / (name[:-4] if (name.endswith(".bz2") and not keep_compressed) else name)
        if name.endswith(".bz2") and not keep_compressed and final_dat.exists() and final_dat.stat().st_size > 0:
            return name, True, "already extracted"

        dl_path = target_dir / name
        ok = download_file_with_retries(
            entry["url"],
            dl_path,
            expected_md5=entry["md5"],
            expected_size=entry["size"],
        )
        if not ok:
            return name, False, "download failed"

        if name.endswith(".bz2") and not keep_compressed:
            try:
                decompress_bz2(dl_path, remove_src=True)
            except Exception as e:
                return name, False, f"decompress failed: {e}"
            return name, True, "downloaded & extracted"

        return name, True, "downloaded"

    failed = []
    completed = 0
    with concurrent.futures.ThreadPoolExecutor(max_workers=max(1, jobs)) as pool:
        future_map = {pool.submit(process_one, entry): entry for entry in files}
        for future in concurrent.futures.as_completed(future_map):
            name, ok, status = future.result()
            completed += 1
            prefix = "OK" if ok else "FAIL"
            print(f"  [{completed}/{len(files)}] {prefix}: {name} ({status})", flush=True)
            if not ok:
                failed.append(name)

    if failed:
        print(f"ERROR: {len(failed)} file(s) failed for {label}: {', '.join(failed)}", file=sys.stderr)
        return False
    return True


def download_spcc_database(target_dir: Path, dry_run: bool) -> bool:
    print("\n=== Siril SPCC Sensor/Filter Database (GitLab) ===", flush=True)
    print(f"Archive URL: {SPCC_DB_ARCHIVE_URL}", flush=True)
    print(f"Target directory: {target_dir}", flush=True)

    if dry_run:
        return True

    target_dir.mkdir(parents=True, exist_ok=True)
    archive_path = target_dir / "siril-spcc-database-main.tar.gz"
    ok = download_file_with_retries(SPCC_DB_ARCHIVE_URL, archive_path)
    if not ok:
        print("ERROR: Failed to download siril-spcc-database archive.", file=sys.stderr)
        return False

    extracted_count = 0
    with tarfile.open(archive_path, "r:gz") as tf:
        members = tf.getmembers()
        # Strip leading top-level directory (siril-spcc-database-main/)
        for member in members:
            parts = Path(member.name).parts
            if len(parts) <= 1:
                continue
            rel_path = Path(*parts[1:])
            dest = target_dir / rel_path
            if member.isdir():
                dest.mkdir(parents=True, exist_ok=True)
            elif member.isfile():
                dest.parent.mkdir(parents=True, exist_ok=True)
                src_f = tf.extractfile(member)
                if src_f is not None:
                    with src_f, dest.open("wb") as out_f:
                        shutil.copyfileobj(src_f, out_f)
                    extracted_count += 1

    archive_path.unlink(missing_ok=True)
    print(f"  Extracted {extracted_count} files into {target_dir}", flush=True)
    return True


def write_blastro_config(
    config_path: Path,
    astrometry_dir: Path | None,
    spcc_catalog_dir: Path | None,
    spcc_db_dir: Path | None,
) -> None:
    """Update BLastro's QSettings INI config (~/.config/BLastro/BLastro.conf) cleanly."""
    config_path.parent.mkdir(parents=True, exist_ok=True)
    lines = config_path.read_text(encoding="utf-8").splitlines() if config_path.exists() else []

    updates = {}
    if astrometry_dir is not None:
        updates["SirilAstrometryCatalogFolder"] = str(astrometry_dir)
    if spcc_catalog_dir is not None:
        updates["SirilSpccCatalogFolder"] = str(spcc_catalog_dir)
    if spcc_db_dir is not None:
        updates["SirilSpccDatabaseFolder"] = str(spcc_db_dir)

    if not updates:
        return

    in_prefs = False
    prefs_found = False
    remaining = dict(updates)
    new_lines = []

    for line in lines:
        stripped = line.strip()
        if stripped.startswith("[") and stripped.endswith("]"):
            if in_prefs and remaining:
                for k, v in remaining.items():
                    new_lines.append(f"{k}={v}")
                remaining.clear()
            in_prefs = stripped == "[Preferences]"
            if in_prefs:
                prefs_found = True
            new_lines.append(line)
            continue

        if in_prefs and "=" in stripped and not stripped.startswith(("#", ";")):
            key = stripped.split("=", 1)[0].strip()
            if key in remaining:
                new_lines.append(f"{key}={remaining.pop(key)}")
                continue

        new_lines.append(line)

    if in_prefs and remaining:
        for k, v in remaining.items():
            new_lines.append(f"{k}={v}")
        remaining.clear()

    if not prefs_found:
        if new_lines and new_lines[-1].strip() != "":
            new_lines.append("")
        new_lines.append("[Preferences]")
        for k, v in remaining.items():
            new_lines.append(f"{k}={v}")

    config_path.write_text("\n".join(new_lines) + "\n", encoding="utf-8")
    print(f"\nUpdated BLastro config: {config_path}", flush=True)
    for k, v in updates.items():
        print(f"  Preferences/{k} = {v}", flush=True)


def main() -> int:
    parser = argparse.ArgumentParser(
        description="Download Siril Gaia DR3 catalogs and SPCC database for BLastro."
    )
    parser.add_argument(
        "--dest",
        type=Path,
        required=True,
        help="Destination root directory (e.g. /mnt/raid/media/astro/SirilData).",
    )
    parser.add_argument(
        "--components",
        nargs="+",
        choices=["all", "astrometry", "spcc-catalog", "spcc-database"],
        default=["all"],
        help="Which Siril datasets to download (default: all).",
    )
    parser.add_argument(
        "--spcc-uncompressed",
        action="store_true",
        help="Download uncompressed SPCC .dat files directly from Zenodo 17988559 instead of .dat.bz2 from 14697692.",
    )
    parser.add_argument(
        "--keep-compressed",
        action="store_true",
        help="Keep downloaded .dat.bz2 files compressed instead of extracting to .dat.",
    )
    parser.add_argument(
        "--jobs",
        type=int,
        default=4,
        help="Number of concurrent download workers (default: 4).",
    )
    parser.add_argument(
        "--dry-run",
        action="store_true",
        help="Query repository manifests and show file counts/sizes without downloading.",
    )
    parser.add_argument(
        "--write-config",
        action="store_true",
        help="Write downloaded catalog folder paths into BLastro's QSettings config file.",
    )
    parser.add_argument(
        "--write-config-only",
        action="store_true",
        help="Only write the catalog folder paths into BLastro's QSettings config file without downloading.",
    )
    parser.add_argument(
        "--config-file",
        type=Path,
        default=Path.home() / ".config" / "BLastro" / "BLastro.conf",
        help="Path to BLastro QSettings config file (default: ~/.config/BLastro/BLastro.conf).",
    )
    args = parser.parse_args()

    selected = set(args.components)
    if "all" in selected:
        selected = {"astrometry", "spcc-catalog", "spcc-database"}

    dest = args.dest.expanduser().resolve()
    astrometry_dir = dest / "astrometry"
    spcc_catalog_dir = dest / "spcc_catalog"
    spcc_db_dir = dest / "spcc_database"

    if args.write_config_only:
        write_blastro_config(
            args.config_file.expanduser(),
            astrometry_dir if "astrometry" in selected else None,
            spcc_catalog_dir if "spcc-catalog" in selected else None,
            spcc_db_dir if "spcc-database" in selected else None,
        )
        return 0

    ok = True
    if "spcc-database" in selected:
        ok = download_spcc_database(spcc_db_dir, dry_run=args.dry_run) and ok

    if "astrometry" in selected:
        ok = (
            download_zenodo_catalog(
                "Siril Gaia DR3 Astrometry Catalogue",
                ASTROMETRY_ZENODO_ID,
                astrometry_dir,
                jobs=args.jobs,
                keep_compressed=args.keep_compressed,
                dry_run=args.dry_run,
            )
            and ok
        )

    if "spcc-catalog" in selected:
        rec_id = SPCC_CATALOG_UNCOMPRESSED_ZENODO_ID if args.spcc_uncompressed else SPCC_CATALOG_ZENODO_ID
        ok = (
            download_zenodo_catalog(
                "Siril Gaia DR3 Spectrophotometric (XP) Catalogue",
                rec_id,
                spcc_catalog_dir,
                jobs=args.jobs,
                keep_compressed=args.keep_compressed,
                dry_run=args.dry_run,
            )
            and ok
        )

    if ok and args.write_config and not args.dry_run:
        write_blastro_config(
            args.config_file.expanduser(),
            astrometry_dir if "astrometry" in selected else None,
            spcc_catalog_dir if "spcc-catalog" in selected else None,
            spcc_db_dir if "spcc-database" in selected else None,
        )

    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())

#!/usr/bin/env python3
"""
Overgrid Open Plugin Registry Bot & Validator.

Supports:
  1. `validate`        - Validates docs/registry/registry.json schema, blocklist, and metadata.
  2. `submit-issue`    - Processes a public GitHub Issue submission from ANY user on the internet:
                         resolves GitHub Release or direct HTTPS .goplugin URL, validates ZIP
                         (Zip-Slip / Zip-Bomb / plugin.json / PE64 DLL / theme JSON), enforces
                         anti-hijacking ownership lock, computes SHA-256, and updates registry.json.
  3. `sync`            - Polls GitHub Releases for all registered plugins (auto-updating versions
                         & SHA-256) and auto-discovers public repos tagged `overgrid-plugin`.
"""

from __future__ import annotations

import argparse
import datetime as dt
import hashlib
import io
import json
import os
import re
import struct
import sys
import urllib.error
import urllib.request
import zipfile
from pathlib import Path
from typing import Any

REGISTRY_PATH = Path("docs/registry/registry.json")
MAX_ARCHIVE_BYTES = 64 * 1024 * 1024       # 64 MB compressed
MAX_UNCOMPRESSED_BYTES = 200 * 1024 * 1024 # 200 MB uncompressed (zip-bomb defense)
MAX_ZIP_ENTRIES = 2000
USER_AGENT = "Overgrid-Registry-Bot/1.0"

PLUGIN_ID_RE = re.compile(r"^[a-zA-Z0-9._-]{2,96}$")
SHA256_RE = re.compile(r"^[0-9a-fA-F]{64}$")
VALID_CATEGORIES = {"media", "widgets", "themes", "utilities", "integrations"}
VALID_TRUST = {"official", "verified", "community"}
VALID_PERMISSIONS = {"network", "webview2", "hooks", "filesystem", "audio", "process"}


class BotError(Exception):
    pass


def parse_semver(ver: str) -> tuple[int, int, int, int] | None:
    s = (ver or "").strip()
    if s.startswith(("v", "V")):
        s = s[1:]
    s = re.split(r"[-+]", s, maxsplit=1)[0]
    if not s:
        return None
    parts = s.split(".")
    if len(parts) > 4:
        return None
    nums: list[int] = []
    for p in parts:
        if not p.isdigit():
            return None
        nums.append(int(p))
    while len(nums) < 4:
        nums.append(0)
    return tuple(nums)  # type: ignore[return-value]


def is_newer_version(remote: str, local: str) -> bool:
    r = parse_semver(remote)
    l = parse_semver(local)
    if r is None or l is None:
        return False
    return r > l


def http_request_bytes(url: str, accept: str | None = None, max_bytes: int = MAX_ARCHIVE_BYTES) -> bytes:
    if not url.startswith("https://"):
        raise BotError(f"Only HTTPS URLs are allowed: {url}")
    headers = {"User-Agent": USER_AGENT}
    if accept:
        headers["Accept"] = accept
    token = os.environ.get("GITHUB_TOKEN") or os.environ.get("GH_TOKEN")
    if token and ("api.github.com" in url or "github.com" in url):
        headers["Authorization"] = f"Bearer {token}"

    req = urllib.request.Request(url, headers=headers)
    try:
        with urllib.request.urlopen(req, timeout=30) as resp:
            if resp.status != 200:
                raise BotError(f"HTTP {resp.status} while fetching {url}")
            chunks: list[bytes] = []
            total = 0
            while True:
                buf = resp.read(65536)
                if not buf:
                    break
                total += len(buf)
                if total > max_bytes:
                    raise BotError(f"File exceeds maximum allowed size ({max_bytes // (1024 * 1024)} MB)")
                chunks.append(buf)
            return b"".join(chunks)
    except urllib.error.HTTPError as e:
        raise BotError(f"HTTP {e.code} while fetching {url}: {e.reason}") from e
    except urllib.error.URLError as e:
        raise BotError(f"Network error while fetching {url}: {e.reason}") from e


def http_get_json(url: str) -> Any:
    raw = http_request_bytes(url, accept="application/vnd.github+json", max_bytes=4 * 1024 * 1024)
    return json.loads(raw.decode("utf-8"))


def parse_github_repo(source: str) -> tuple[str, str] | None:
    s = (source or "").strip()
    for prefix in ("github:", "https://github.com/", "http://github.com/", "github.com/"):
        if s.lower().startswith(prefix):
            s = s[len(prefix):]
            break
    else:
        if "://" in s:
            return None
    s = re.split(r"[?#]", s, maxsplit=1)[0].strip("/")
    parts = s.split("/")
    if len(parts) < 2:
        return None
    owner, repo = parts[0], parts[1]
    if repo.endswith(".git"):
        repo = repo[:-4]
    seg_re = re.compile(r"^[a-zA-Z0-9._-]{1,100}$")
    if not seg_re.match(owner) or not seg_re.match(repo):
        return None
    return owner, repo


def validate_pe64_dll(data: bytes, filename: str) -> None:
    if len(data) < 0x100 or data[:2] != b"MZ":
        raise BotError(f"{filename}: invalid PE header (missing MZ signature)")
    pe_offset = struct.unpack_from("<I", data, 0x3C)[0]
    if pe_offset + 24 > len(data) or data[pe_offset:pe_offset + 4] != b"PE\x00\x00":
        raise BotError(f"{filename}: corrupted PE signature")
    machine, _num_sec, _ts, _sym, _nsym, _opt_sz, characteristics = struct.unpack_from(
        "<HHIIIHH", data, pe_offset + 4
    )
    if machine != 0x8664:
        raise BotError(f"{filename}: unsupported architecture 0x{machine:04X} (Overgrid requires Windows x64 / AMD64)")
    if (characteristics & 0x2000) == 0:
        raise BotError(f"{filename}: PE binary is not a DLL (IMAGE_FILE_DLL flag missing)")


def inspect_goplugin_archive(archive_bytes: bytes) -> dict[str, Any]:
    """Safely inspects a .goplugin/.zip archive in memory (Zip-Slip, Zip-Bomb, plugin.json, PE64, theme)."""
    try:
        zf = zipfile.ZipFile(io.BytesIO(archive_bytes))
    except zipfile.BadZipFile as e:
        raise BotError(f"Invalid .goplugin ZIP archive: {e}") from e

    with zf:
        infos = zf.infolist()
        if len(infos) == 0:
            raise BotError("Archive is empty")
        if len(infos) > MAX_ZIP_ENTRIES:
            raise BotError(f"Archive contains too many entries ({len(infos)} > {MAX_ZIP_ENTRIES})")

        total_uncompressed = 0
        manifest_entry: zipfile.ZipInfo | None = None
        root_prefix = ""

        for info in infos:
            norm = info.filename.replace("\\", "/")
            if norm.startswith("/") or re.match(r"^[a-zA-Z]:", norm) or ".." in norm.split("/"):
                raise BotError(f"Unsafe path detected in archive (Zip-Slip): {info.filename}")
            total_uncompressed += info.file_size
            if total_uncompressed > MAX_UNCOMPRESSED_BYTES:
                raise BotError("Uncompressed archive size exceeds 200 MB safety limit")

            parts = [p for p in norm.split("/") if p]
            if len(parts) == 1 and parts[0].lower() == "plugin.json":
                manifest_entry = info
                root_prefix = ""
            elif len(parts) == 2 and parts[1].lower() == "plugin.json" and manifest_entry is None:
                manifest_entry = info
                root_prefix = parts[0] + "/"

        if manifest_entry is None:
            raise BotError("Archive does not contain plugin.json at root or one nested directory")

        try:
            manifest = json.loads(zf.read(manifest_entry).decode("utf-8-sig"))
        except Exception as e:
            raise BotError(f"Invalid plugin.json: {e}") from e

        if not isinstance(manifest, dict):
            raise BotError("plugin.json root must be a JSON object")

        pid = str(manifest.get("id", "")).strip()
        if not PLUGIN_ID_RE.match(pid) or ".." in pid:
            raise BotError(f"Invalid plugin id in plugin.json: '{pid}'")

        name = str(manifest.get("name") or pid).strip()
        version = str(manifest.get("version", "")).strip()
        if parse_semver(version) is None:
            raise BotError(f"Invalid SemVer version in plugin.json: '{version}'")

        api_ver = str(manifest.get("apiVersion", "4.0")).strip()
        av = parse_semver(api_ver)
        if av is None or av[0] < 3 or av[0] > 5:
            raise BotError(f"Unsupported apiVersion '{api_ver}' (expected 3.x, 4.x, or 5.x)")

        theme_file = str(manifest.get("themeFile", "")).strip()
        native_dll = str(manifest.get("nativeDll", "")).strip()
        if not theme_file and not native_dll:
            raise BotError("plugin.json must declare at least 'themeFile' or 'nativeDll'")

        def find_member(rel_path: str) -> zipfile.ZipInfo | None:
            target = (root_prefix + rel_path.replace("\\", "/")).lstrip("/")
            for info in infos:
                if info.filename.replace("\\", "/").lstrip("/").lower() == target.lower():
                    return info
            return None

        if theme_file:
            ti = find_member(theme_file)
            if ti is None:
                raise BotError(f"Declared themeFile '{theme_file}' not found in archive")
            try:
                theme_obj = json.loads(zf.read(ti).decode("utf-8-sig"))
            except Exception as e:
                raise BotError(f"Invalid JSON in themeFile '{theme_file}': {e}") from e
            if not isinstance(theme_obj, dict) or not theme_obj:
                raise BotError(f"themeFile '{theme_file}' must be a non-empty JSON object")

        if native_dll:
            di = find_member(native_dll)
            if di is None:
                raise BotError(f"Declared nativeDll '{native_dll}' not found in archive")
            validate_pe64_dll(zf.read(di), native_dll)

        return {
            "manifest": manifest,
            "id": pid,
            "name": name,
            "version": version,
            "apiVersion": api_ver,
            "isZeroCodeTheme": bool(theme_file and not native_dll),
            "sha256": hashlib.sha256(archive_bytes).hexdigest(),
            "sizeBytes": len(archive_bytes),
        }


def select_best_release_asset(release: dict[str, Any], asset_pattern: str = "") -> dict[str, Any] | None:
    assets = release.get("assets")
    if not isinstance(assets, list):
        return None
    pat_low = asset_pattern.lower().strip()
    best_score = -1
    best_asset = None
    for a in assets:
        if not isinstance(a, dict):
            continue
        name = str(a.get("name", ""))
        url = str(a.get("browser_download_url", ""))
        if not name or not url.startswith("https://"):
            continue
        low = name.lower()
        if low.endswith(".goplugin"):
            score = 50
        elif low.endswith(".zip"):
            score = 25
        else:
            continue
        if pat_low and pat_low in low:
            score += 30
        if "win-x64" in low or "x64" in low:
            score += 15
        if "native" in low:
            score += 10
        if score > best_score:
            best_score = score
            best_asset = a
    return best_asset


def load_registry(path: Path = REGISTRY_PATH) -> dict[str, Any]:
    if not path.exists():
        return {
            "schemaVersion": 1,
            "name": "Overgrid Official Open Registry",
            "updatedAt": dt.datetime.now(dt.timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ"),
            "revokedIds": [],
            "plugins": [],
        }
    data = json.loads(path.read_text(encoding="utf-8"))
    data.setdefault("revokedIds", [])
    data.setdefault("plugins", [])
    return data


def save_registry(data: dict[str, Any], path: Path = REGISTRY_PATH) -> None:
    data["updatedAt"] = dt.datetime.now(dt.timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ")
    # Deterministic ordering: official -> verified -> community, then alphabetically by name
    trust_rank = {"official": 2, "verified": 1, "community": 0}
    data["plugins"].sort(
        key=lambda p: (-trust_rank.get(str(p.get("trustLevel", "community")).lower(), 0), str(p.get("name", "")).lower())
    )
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(data, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")


def validate_registry(path: Path = REGISTRY_PATH) -> int:
    data = load_registry(path)
    if data.get("schemaVersion") != 1:
        raise BotError("schemaVersion must be 1")
    if not isinstance(data.get("plugins"), list):
        raise BotError("plugins must be a list")
    revoked = data.get("revokedIds", [])
    if not isinstance(revoked, list):
        raise BotError("revokedIds must be a list")

    seen: set[str] = set()
    for idx, p in enumerate(data["plugins"]):
        if not isinstance(p, dict):
            raise BotError(f"Plugin entry #{idx} must be an object")
        pid = str(p.get("id", ""))
        if not PLUGIN_ID_RE.match(pid) or ".." in pid:
            raise BotError(f"Invalid plugin id at #{idx}: '{pid}'")
        if pid in seen:
            raise BotError(f"Duplicate plugin id: '{pid}'")
        seen.add(pid)
        if not p.get("name"):
            raise BotError(f"{pid}: missing name")
        if parse_semver(str(p.get("version", ""))) is None:
            raise BotError(f"{pid}: invalid version '{p.get('version')}'")
        dl = str(p.get("downloadUrl", ""))
        repo = str(p.get("repository", ""))
        if not dl and not repo:
            raise BotError(f"{pid}: must provide downloadUrl or repository")
        if dl and not dl.startswith("https://"):
            raise BotError(f"{pid}: downloadUrl must use https://")
        sha = str(p.get("sha256", ""))
        if sha and not SHA256_RE.match(sha):
            raise BotError(f"{pid}: sha256 must be 64 hex chars")
        trust = str(p.get("trustLevel", "community")).lower()
        if trust not in VALID_TRUST:
            raise BotError(f"{pid}: invalid trustLevel '{trust}'")
    return len(seen)


def parse_issue_form(body: str) -> dict[str, str]:
    """Parses GitHub Issue Form markdown sections (`### Heading\\n\\nValue`)."""
    sections: dict[str, str] = {}
    current_key: str | None = None
    buf: list[str] = []
    for line in (body or "").splitlines():
        if line.startswith("### "):
            if current_key is not None:
                val = "\n".join(buf).strip()
                if val != "_No response_":
                    sections[current_key] = val
            current_key = line[4:].strip().lower()
            buf = []
        elif current_key is not None:
            buf.append(line)
    if current_key is not None:
        val = "\n".join(buf).strip()
        if val != "_No response_":
            sections[current_key] = val
    return sections


def upsert_plugin_from_source(
    reg: dict[str, Any],
    source: str,
    submitter_login: str = "",
    category_override: str = "",
    tags_override: list[str] | None = None,
    permissions_override: list[str] | None = None,
    desc_override: str = "",
) -> dict[str, Any]:
    repo_tuple = parse_github_repo(source)
    download_url = ""
    repo_url = ""
    release_tag = ""

    if repo_tuple:
        owner, repo = repo_tuple
        repo_url = f"https://github.com/{owner}/{repo}"
        rel = http_get_json(f"https://api.github.com/repos/{owner}/{repo}/releases/latest")
        if rel.get("draft"):
            raise BotError(f"Latest release of {owner}/{repo} is a draft")
        asset = select_best_release_asset(rel)
        if not asset:
            raise BotError(f"Latest release of {owner}/{repo} has no .goplugin or .zip asset")
        download_url = str(asset["browser_download_url"])
        release_tag = str(rel.get("tag_name", ""))
    elif source.startswith("https://"):
        download_url = source.strip()
    else:
        raise BotError("Source must be a GitHub repository (owner/repo) or an HTTPS .goplugin URL")

    archive_bytes = http_request_bytes(download_url)
    info = inspect_goplugin_archive(archive_bytes)
    m = info["manifest"]
    pid = info["id"]

    revoked = {str(x).lower() for x in reg.get("revokedIds", [])}
    if pid.lower() in revoked:
        raise BotError(f"Plugin id '{pid}' is on the security blocklist and cannot be published")

    # Anti-hijacking ownership check if plugin already exists
    existing_idx = next((i for i, p in enumerate(reg["plugins"]) if p.get("id") == pid), None)
    existing = reg["plugins"][existing_idx] if existing_idx is not None else None
    if existing is not None:
        existing_trust = str(existing.get("trustLevel", "community")).lower()
        existing_repo = parse_github_repo(str(existing.get("repository", "")))
        if existing_trust == "official" and submitter_login.lower() not in ("", "men4il"):
            raise BotError(f"Plugin '{pid}' is an official plugin and can only be updated by its maintainer")
        if existing_repo and repo_tuple and existing_repo[0].lower() != repo_tuple[0].lower():
            raise BotError(
                f"Ownership mismatch for '{pid}': registered to {existing_repo[0]}/{existing_repo[1]}, "
                f"cannot be overwritten by {repo_tuple[0]}/{repo_tuple[1]}"
            )
        if existing_repo and not repo_tuple:
            raise BotError(f"Plugin '{pid}' is linked to a GitHub repository and cannot be overwritten by a raw URL")

    # Determine trust level safely:
    # - Preserve existing official/verified status on legitimate updates
    # - Zero-Code themes (no DLL) are safe declarative JSON -> auto-verified
    # - Community native DLLs -> community (in-app consent guard shown before install)
    if existing is not None and str(existing.get("trustLevel", "")).lower() in ("official", "verified"):
        trust_level = str(existing["trustLevel"]).lower()
    elif info["isZeroCodeTheme"]:
        trust_level = "verified"
    else:
        trust_level = "community"

    kind = str(m.get("kind") or ("theme" if info["isZeroCodeTheme"] else "logic")).strip().lower()
    category = (category_override or str(m.get("category") or "")).strip().lower()
    if category not in VALID_CATEGORIES:
        category = "themes" if kind == "theme" else ("widgets" if kind == "widget" else "utilities")

    tags = tags_override if tags_override else [str(t).strip() for t in m.get("tags", []) if str(t).strip()]
    perms = permissions_override if permissions_override else [
        str(p).strip().lower() for p in m.get("permissions", []) if str(p).strip().lower() in VALID_PERMISSIONS
    ]
    if not info["isZeroCodeTheme"] and not perms:
        perms = ["native-dll"]

    author = str(m.get("author") or (repo_tuple[0] if repo_tuple else submitter_login) or "Community").strip()
    description = (desc_override or str(m.get("description") or "")).strip() or pid
    final_repo = repo_url or str(m.get("repository") or "").strip()

    entry = {
        "id": pid,
        "name": info["name"],
        "version": info["version"],
        "apiVersion": info["apiVersion"],
        "minHostVersion": str(m.get("minHostVersion") or "3.0.0").strip(),
        "author": author,
        "description": description[:280],
        "kind": kind,
        "category": category,
        "tags": tags[:8],
        "permissions": perms[:6],
        "trustLevel": trust_level,
        "repository": final_repo,
        "downloadUrl": download_url,
        "sha256": info["sha256"],
        "sizeBytes": info["sizeBytes"],
        "updatedAt": dt.datetime.now(dt.timezone.utc).strftime("%Y-%m-%d"),
    }
    if release_tag:
        entry["releaseTag"] = release_tag

    if existing_idx is not None:
        reg["plugins"][existing_idx] = entry
    else:
        reg["plugins"].append(entry)
    return entry


def cmd_submit_repo(args: argparse.Namespace) -> int:
    source = (args.repo or "").strip()
    if not source:
        raise BotError("Не указана ссылка на GitHub-репозиторий (owner/repo)")
    if parse_github_repo(source) is None:
        raise BotError(f"Некорректный GitHub-репозиторий: '{source}'")

    reg = load_registry()
    entry = upsert_plugin_from_source(
        reg,
        source=source,
        submitter_login="",
        category_override=(args.category or "").strip().lower(),
    )
    validate_registry_obj_and_save(reg)

    if args.result_json:
        Path(args.result_json).write_text(json.dumps(entry, ensure_ascii=False, indent=2), encoding="utf-8")
    print(f"PUBLISHED: {entry['id']} v{entry['version']} ({entry['trustLevel']}) sha256={entry['sha256']}")
    return 0


def cmd_submit_issue(args: argparse.Namespace) -> int:
    body = Path(args.body_file).read_text(encoding="utf-8") if args.body_file else os.environ.get("ISSUE_BODY", "")
    submitter = args.submitter or os.environ.get("ISSUE_AUTHOR", "")
    fields = parse_issue_form(body)

    # Support Russian & English Issue Form headings
    source = ""
    for k, v in fields.items():
        if any(tok in k for tok in ("репозиторий", "repository", "url", "ссылка", "источник")):
            source = v.splitlines()[0].strip()
            break
    if not source:
        raise BotError("Не указан GitHub-репозиторий или HTTPS-ссылка на .goplugin")

    category = ""
    for k, v in fields.items():
        if "категор" in k or "category" in k:
            category = v.split()[0].strip().lower()
            break

    tags: list[str] = []
    for k, v in fields.items():
        if "тег" in k or "tag" in k:
            tags = [t.strip().lstrip("#") for t in re.split(r"[,;\s]+", v) if t.strip()]
            break

    perms: list[str] = []
    for k, v in fields.items():
        if "права" in k or "permission" in k:
            for line in v.splitlines():
                m_chk = re.match(r"^\s*-\s*\[[xX]\]\s*([a-zA-Z0-9_-]+)", line)
                if m_chk:
                    perms.append(m_chk.group(1).lower())
            if not perms:
                perms = [p.strip().lower() for p in re.split(r"[,;\s]+", v) if p.strip().lower() in VALID_PERMISSIONS]
            break

    desc = ""
    for k, v in fields.items():
        if "описан" in k or "description" in k:
            desc = v.strip()
            break

    reg = load_registry()
    entry = upsert_plugin_from_source(
        reg,
        source=source,
        submitter_login=submitter,
        category_override=category,
        tags_override=tags,
        permissions_override=perms,
        desc_override=desc,
    )
    validate_registry_obj_and_save(reg)

    if args.result_json:
        Path(args.result_json).write_text(json.dumps(entry, ensure_ascii=False, indent=2), encoding="utf-8")
    print(f"PUBLISHED: {entry['id']} v{entry['version']} ({entry['trustLevel']}) sha256={entry['sha256']}")
    return 0


def validate_registry_obj_and_save(reg: dict[str, Any]) -> None:
    save_registry(reg)
    validate_registry()


def cmd_sync(args: argparse.Namespace) -> int:
    reg = load_registry()
    changed = 0

    # 1. Auto-update every registered plugin backed by a GitHub repository
    for idx, p in enumerate(list(reg["plugins"])):
        repo_str = str(p.get("repository", ""))
        repo_tuple = parse_github_repo(repo_str)
        if not repo_tuple:
            continue
        # Skip bundled packages hosted directly inside Men4il/Overgrid docs/registry/packages
        if "raw.githubusercontent.com/Men4il/Overgrid/" in str(p.get("downloadUrl", "")):
            continue
        owner, repo = repo_tuple
        try:
            rel = http_get_json(f"https://api.github.com/repos/{owner}/{repo}/releases/latest")
            if rel.get("draft") or rel.get("prerelease"):
                continue
            tag = str(rel.get("tag_name", ""))
            if not is_newer_version(tag, str(p.get("version", ""))):
                continue
            updated = upsert_plugin_from_source(reg, f"{owner}/{repo}", submitter_login=owner)
            print(f"UPDATED: {updated['id']} -> v{updated['version']}")
            changed += 1
        except Exception as e:
            print(f"WARN: skipped sync for {p.get('id')}: {e}", file=sys.stderr)

    # 2. Open-Network Auto-Discovery: find public GitHub repositories tagged `overgrid-plugin`
    if args.discover_topic:
        try:
            search = http_get_json(
                "https://api.github.com/search/repositories?q=topic:overgrid-plugin+archived:false&sort=updated&per_page=50"
            )
            for item in search.get("items", []):
                full_name = str(item.get("full_name", ""))
                if not full_name or item.get("fork"):
                    continue
                if full_name.lower() == "men4il/overgrid":
                    continue
                try:
                    existing_by_repo = next(
                        (p for p in reg["plugins"] if full_name.lower() in str(p.get("repository", "")).lower()),
                        None,
                    )
                    rel = http_get_json(f"https://api.github.com/repos/{full_name}/releases/latest")
                    if rel.get("draft") or rel.get("prerelease"):
                        continue
                    tag = str(rel.get("tag_name", ""))
                    if existing_by_repo and not is_newer_version(tag, str(existing_by_repo.get("version", ""))):
                        continue
                    ent = upsert_plugin_from_source(reg, full_name, submitter_login=full_name.split("/")[0])
                    print(f"DISCOVERED: {ent['id']} v{ent['version']} from {full_name}")
                    changed += 1
                except Exception as e:
                    print(f"INFO: skipped topic repo {full_name}: {e}", file=sys.stderr)
        except Exception as e:
            print(f"WARN: topic discovery failed: {e}", file=sys.stderr)

    if changed > 0:
        validate_registry_obj_and_save(reg)
    print(f"SYNC_DONE: {changed} change(s)")
    return 0


def cmd_inspect(args: argparse.Namespace) -> int:
    data = Path(args.file).read_bytes()
    info = inspect_goplugin_archive(data)
    print(json.dumps({
        "id": info["id"],
        "name": info["name"],
        "version": info["version"],
        "apiVersion": info["apiVersion"],
        "isZeroCodeTheme": info["isZeroCodeTheme"],
        "sha256": info["sha256"],
        "sizeBytes": info["sizeBytes"],
    }, ensure_ascii=False, indent=2))
    return 0


def main() -> int:
    parser = argparse.ArgumentParser(description="Overgrid Open Plugin Registry Bot")
    sub = parser.add_subparsers(dest="cmd", required=True)

    sub.add_parser("validate", help="Validate docs/registry/registry.json")

    p_repo = sub.add_parser("submit-repo", help="Validate & publish a plugin directly from a GitHub repo slug/URL")
    p_repo.add_argument("--repo", required=True)
    p_repo.add_argument("--category", default="")
    p_repo.add_argument("--result-json", default="")

    p_sub = sub.add_parser("submit-issue", help="Process public GitHub Issue submission")
    p_sub.add_argument("--body-file", default="")
    p_sub.add_argument("--submitter", default="")
    p_sub.add_argument("--result-json", default="")

    p_sync = sub.add_parser("sync", help="Sync GitHub Releases and discover topic:overgrid-plugin repos")
    p_sync.add_argument("--discover-topic", action="store_true")

    p_insp = sub.add_parser("inspect", help="Inspect and verify a local .goplugin archive")
    p_insp.add_argument("file")

    args = parser.parse_args()
    try:
        if args.cmd == "validate":
            count = validate_registry()
            print(f"OK: validated {count} plugin(s) in {REGISTRY_PATH}")
            return 0
        if args.cmd == "submit-repo":
            return cmd_submit_repo(args)
        if args.cmd == "submit-issue":
            return cmd_submit_issue(args)
        if args.cmd == "sync":
            return cmd_sync(args)
        if args.cmd == "inspect":
            return cmd_inspect(args)
    except BotError as e:
        print(f"ERROR: {e}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())

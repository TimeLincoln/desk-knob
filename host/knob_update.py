"""Looking for a newer release on GitHub, and installing it. Shared by the settings windows on Linux and Windows.

The only thing sent anywhere is a plain request to GitHub for the latest release; no setting, name or address of yours goes with it.
What is downloaded comes from the repository's own releases, over HTTPS.
"""
import json
import os
import re
import subprocess
import sys
import tarfile
import tempfile
import urllib.request
import zipfile

from knob_version import VERSION

REPO = "TimeLincoln/desk-knob"
API = f"https://api.github.com/repos/{REPO}/releases/latest"
WINDOWS_ZIP = "desk-knob-windows-x64.zip"
HEADERS = {"User-Agent": "desk-knob-update", "Accept": "application/vnd.github+json"}


def parse(version):
    return tuple(int(p) for p in re.findall(r"\d+", version)[:3])


def _open(url):
    if not url.startswith(("https://api.github.com/", "https://github.com/", "https://objects.githubusercontent.com/", "https://codeload.github.com/")):
        raise ValueError(f"not a GitHub address: {url}")
    return urllib.request.urlopen(urllib.request.Request(url, headers=HEADERS), timeout=30)


def latest():
    """The newest release: {version, tag, notes, page, tarball, windows_zip, files}. Raises OSError if GitHub can't be reached."""
    try:
        with _open(API) as r:
            data = json.load(r)
    except (ValueError, OSError) as e:
        raise OSError(f"Can't reach GitHub ({e})") from e
    tag = data.get("tag_name", "")
    if not re.fullmatch(r"v\d+\.\d+\.\d+", tag):
        raise OSError("The latest release has an unexpected name")
    zips = [a for a in data.get("assets", []) if a.get("name") == WINDOWS_ZIP]
    return {"version": tag[1:], "tag": tag, "notes": (data.get("body") or "").strip(), "page": data.get("html_url", ""),
            "tarball": f"https://github.com/{REPO}/archive/refs/tags/{tag}.tar.gz",
            "windows_zip": zips[0]["browser_download_url"] if zips else None,
            "files": {a["name"]: a["browser_download_url"] for a in data.get("assets", []) if a.get("name")}}


def is_newer(info):
    return parse(info["version"]) > parse(VERSION)


def _download(url, path, progress):
    with _open(url) as r, open(path, "wb") as f:
        total, done = int(r.headers.get("Content-Length") or 0), 0
        while chunk := r.read(1 << 16):
            f.write(chunk)
            done += len(chunk)
            if progress and total:
                progress(done / total)


def _extract_tar(path, into):
    with tarfile.open(path) as tar:
        for m in tar.getmembers():  # nothing may land outside the folder
            target = os.path.realpath(os.path.join(into, m.name))
            if not target.startswith(os.path.realpath(into) + os.sep) or m.issym() or m.islnk():
                raise OSError(f"Unsafe file in the download: {m.name}")
        tar.extractall(into)
    folders = [d for d in os.listdir(into) if os.path.isdir(os.path.join(into, d))]
    return os.path.join(into, folders[0])


def install(info, progress=None):
    """Downloads and installs a release. Returns what to tell the user. On Windows the installer carries on after this
    returns, and restarts the program (this window closes)."""
    work = tempfile.mkdtemp(prefix="desk-knob-update-")
    frozen = getattr(sys, "frozen", False)
    if os.name == "nt":
        if frozen:
            if not info["windows_zip"]:
                raise OSError("This release has no Windows program attached")
            archive = os.path.join(work, "update.zip")
            _download(info["windows_zip"], archive, progress)
            folder = os.path.join(work, "unzipped")
            with zipfile.ZipFile(archive) as z:
                z.extractall(folder)
            script = os.path.join(folder, "install.ps1")
        else:
            archive = os.path.join(work, "update.tar.gz")
            _download(info["tarball"], archive, progress)
            script = os.path.join(_extract_tar(archive, work), "windows", "install.ps1")
        if not os.path.exists(script):
            raise OSError("The download has no installer")
        flags = 0x00000008 | 0x00000200  # DETACHED_PROCESS | CREATE_NEW_PROCESS_GROUP: it outlives this window
        subprocess.Popen(["powershell", "-NoProfile", "-ExecutionPolicy", "Bypass", "-File", script], creationflags=flags, close_fds=True)
        return f"Installing {info['version']}. The program restarts in a few seconds."
    archive = os.path.join(work, "update.tar.gz")
    _download(info["tarball"], archive, progress)
    folder = _extract_tar(archive, work)
    done = subprocess.run(["bash", os.path.join(folder, "install.sh"), "--update"], cwd=folder, capture_output=True, text=True, timeout=600)
    if done.returncode:
        raise OSError((done.stdout + done.stderr).strip()[-400:] or "The installer failed")
    note = " (" + next((l for l in done.stdout.splitlines() if l.startswith("Note")), "").strip() + ")" if "Note" in done.stdout else ""
    return f"Updated to {info['version']}. Close and open Desk Knob again for the new settings window.{note}"

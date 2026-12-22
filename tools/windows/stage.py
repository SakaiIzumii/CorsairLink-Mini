#!/usr/bin/env python3
"""Prepare an offline CPython/AMD64 runtime and START.cmd in a NEW directory."""
import argparse
from email import message_from_bytes
import hashlib
import io
import json
from pathlib import Path
import re
import tarfile
import tempfile
from urllib.request import urlopen
import zipfile

from packaging.markers import default_environment
from packaging.requirements import Requirement
from packaging.specifiers import SpecifierSet
from packaging.tags import compatible_tags, cpython_tags
from packaging.utils import canonicalize_name, parse_wheel_filename
from packaging.version import Version

HERE = Path(__file__).resolve().parent
PYTHON = "3.14.11"
TARGET = dict(default_environment(), os_name="nt", sys_platform="win32",
              platform_system="Windows", platform_machine="AMD64",
              implementation_name="cpython", platform_python_implementation="CPython",
              python_version="3.14", python_full_version=PYTHON, implementation_version=PYTHON)
TAGS = set(cpython_tags((3, 14), abis=["cp314"], platforms=["win_amd64"]))
TAGS.update(compatible_tags((3, 14), interpreter="cp314", platforms=["win_amd64"]))
NOTICE = """CorsairLink Mini - Windows x64 offline runtime
Python embeddable distribution: see LICENSE.txt. The original python314._pth is
unchanged. START.cmd appends only the extracted bundle root to the import path.
Python packages and their licenses are under *.dist-info; see also pyserial-LICENSE.txt.
See pinned.json for the upstream distribution URLs, sizes and SHA-256 digests.
esptool and espsecure 5.7.0: GPL-2.0-or-later (esptool-5.7.0.dist-info/licenses/LICENSE).
The installed modules and stub data are taken verbatim from Espressif's source
distribution. The unrelated eFuse and remote-server modules are not installed.
Only generation 2 flasher stubs are shipped (see targets/stub_flasher/2 under
esptool/). Python installer sources are in the root of the bundle. The firmware
runs separately on the board.
"""


def check(ok, message):
    if not ok:
        raise ValueError(message)


def fetch(pin, cache, offline):
    name, size, url = pin["filename"], pin["size"], pin["url"]
    check(re.fullmatch(r"[a-zA-Z0-9][a-zA-Z0-9_.+-]+", name), name)
    check(url.startswith(("https://www.python.org/ftp/", "https://files.pythonhosted.org/"))
          and url.endswith("/" + name), name)
    path = cache / name
    if path.exists() or offline:
        data = path.read_bytes()
    else:
        with urlopen(url, timeout=90) as response:
            data = response.read(size + 1)
    check(len(data) == size and hashlib.sha256(data).hexdigest() == pin["sha256"],
          "Size or digest mismatch: " + name)
    if not path.exists():
        with path.open("xb") as f:
            f.write(data)
    return io.BytesIO(data)


def build(out, cache, offline):
    pins = json.loads((HERE / "pinned.json").read_text("utf-8"))
    names, versions, requires = set(), {}, []

    def put(name, data):
        parts = name.split("/")
        check(not re.search(r'[\\\0<>:"|?*]', name) and all(
            p and not p.endswith((" ", ".")) and not re.fullmatch(
                r"(?i)(NUL|AUX|PRN|CON|COM\d|LPT\d)(\..*)?", p) for p in parts),
            "Unsafe member name: " + name)
        check(name.casefold() not in names and not name.lower().endswith(".pth"), name)
        names.add(name.casefold())
        dst = out / "runtime" / name
        dst.parent.mkdir(parents=True, exist_ok=True)
        with dst.open("xb") as f:
            f.write(data)

    for name, pin in pins.items():
        data = fetch(pin, cache, offline)
        if name == "Python":
            with zipfile.ZipFile(data) as z:
                check(z.read("python314._pth").splitlines()[:2] == [b"python314.zip", b"."],
                      "Unexpected Python import path")
                for path in z.namelist():
                    put(path, z.read(path))
            continue
        if name == "pyserial-sdist":
            with tarfile.open(fileobj=data, mode="r:gz") as t:
                put("pyserial-LICENSE.txt", t.extractfile("pyserial-3.5/LICENSE.txt").read())
            continue
        if name == "esptool":
            with tarfile.open(fileobj=data, mode="r:gz") as t:
                for item in t:
                    if item.name.startswith("esptool-5.7.0/esptool/targets/stub_flasher/1/"):
                        continue
                    if item.isfile() and item.name.startswith(("esptool-5.7.0/esptool/", "esptool-5.7.0/espsecure/")):
                        put(item.name.split("/", 1)[1], t.extractfile(item).read())
                meta = t.extractfile("esptool-5.7.0/PKG-INFO").read()
                put("esptool-5.7.0.dist-info/METADATA", meta)
                put("esptool-5.7.0.dist-info/licenses/LICENSE", t.extractfile("esptool-5.7.0/LICENSE").read())
            dist, version = name, Version("5.7.0")
        else:
            dist, version, _, tags = parse_wheel_filename(pin["filename"])
            check(tags & TAGS and dist == canonicalize_name(name), name)
            with zipfile.ZipFile(data) as z:
                meta = z.read(next(p for p in z.namelist() if p.endswith(".dist-info/METADATA")))
                for path in z.namelist():
                    if not path.endswith("/") and ".data/scripts/" not in path:
                        put(path, z.read(path))
        m = message_from_bytes(meta)
        check(canonicalize_name(m["Name"]) == dist and Version(m["Version"]) == version
              and Version(PYTHON) in SpecifierSet(m.get("Requires-Python", "")), name)
        versions[dist] = version
        extras = ("", "serial", "ide", "cli") if name == "esp-pylib" else ("",)
        for text in m.get_all("Requires-Dist", []):
            req = Requirement(text)
            if not req.marker or any(req.marker.evaluate(dict(TARGET, extra=e)) for e in extras):
                requires.append(req)
    for req in requires:
        dep = canonicalize_name(req.name)
        check(dep in versions and versions[dep] in req.specifier, "Missing dependency: " + str(req))
    for path in ("python.exe", "python314.zip", "serial/tools/list_ports_windows.py",
                 "esptool/targets/stub_flasher/2/esp32c5.json", "espsecure/__init__.py",
                 "_cffi_backend.cp314-win_amd64.pyd", "cryptography/hazmat/bindings/_rust.pyd",
                 "esp_idf_nvs_partition_gen/nvs_partition_gen.py"):
        check(path in names, path)
    put("NOTICE.txt", NOTICE.replace("\n", "\r\n").encode("ascii"))
    put("pinned.json", (HERE / "pinned.json").read_bytes())
    cmd = (HERE / "START.cmd").read_text("ascii").replace("\n", "\r\n")
    (out / "START.cmd").write_bytes(cmd.encode("ascii"))
    print(f"Verified {len(pins)} archives, {len(requires)} active dependencies, {len(names)} runtime files.")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path)
    parser.add_argument("--cache", type=Path, required=True)
    parser.add_argument("--offline", action="store_true", help="Use only existing, hash-matched archives.")
    args = parser.parse_args()
    if args.output.exists() or args.output.is_symlink():
        parser.error("Choose a new output directory")
    args.cache.mkdir(parents=True, exist_ok=True)
    args.output.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=args.output.parent) as tmp:
        stage = Path(tmp) / "bundle"
        build(stage, args.cache, args.offline)
        stage.rename(args.output)

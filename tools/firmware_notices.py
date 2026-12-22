#!/usr/bin/env python3
"""Collect firmware notices for the ESP32-C5 reference build. No network or build binaries."""
from __future__ import annotations

import argparse
import os
from pathlib import Path
import re
import shutil
import tempfile

# Relative to a matching ESP-IDF release/v6.1 checkout with submodules.
# Preserve the copyright notices in the radio library READMEs and WPA BSD terms.
IDF_FILES = (
    "LICENSE",
    "docs/en/COPYRIGHT.rst",
    "components/esp_wifi/lib/README.rst",
    "components/esp_wifi/lib/LICENSE",
    "components/esp_phy/lib/README.rst",
    "components/esp_phy/lib/LICENSE",
    "components/esp_coex/lib/README.md",
    "components/esp_coex/lib/LICENSE",
    "components/esp_libc/COPYING.NEWLIB",
    "components/esp_libc/COPYING.picolibc",
    "components/freertos/FreeRTOS-Kernel/LICENSE.md",
    "components/http_parser/LICENSE.txt",
    "components/lwip/lwip/COPYING",
    "components/wpa_supplicant/COPYING",
    "components/wpa_supplicant/README",
    "components/bootloader/subproject/components/micro-ecc/micro-ecc/LICENSE.txt",
    "components/mbedtls/mbedtls/LICENSE",
    "components/mbedtls/mbedtls/tf-psa-crypto/LICENSE",
)
# Relative to the ESP RISC-V compiler root (the directory containing bin/).
RUNTIME_FILES = (
    "share/licenses/gcc/COPYING3",
    "share/licenses/gcc/COPYING.RUNTIME",
    "share/licenses/picolibc/COPYING.NEWLIB",
    "share/licenses/picolibc/COPYING.picolibc",
    "share/licenses/picolibc/COPYING.GPL2",
)
INDEX = """ESP32-C5 firmware: third-party notices
======================================

These notices accompany the application and bootloader, not the host tools.
This is a conservative collection for CorsairLink Mini 1.0.0 on ESP-IDF 6.1.
Some entries cover optional code. Inclusion is not a statement that every
component is linked. Recheck the list if the target, SDK or components change.

See esp-idf/LICENSE and esp-idf/docs/en/COPYRIGHT.rst for the SDK overview.
Under esp-idf/components/:
* esp_wifi, esp_phy, esp_coex: Espressif radio object licenses and notices.
* esp_libc: Newlib and Picolibc notices. See also the toolchain notices.
* freertos: MIT license. FreeRTOS Kernel V10.5.1 (ESP-IDF SMP modified).
  Copyright (C) 2021 Amazon.com, Inc. or its affiliates. All Rights Reserved.
* http_parser: NGINX / Joyent and other Node contributors, MIT.
* lwip: BSD license. See also lwip-notices.txt for source file attributions.
* wpa_supplicant: BSD terms in README; see COPYING for attribution.
* mbedtls: Mbed TLS and TF-PSA-Crypto, Apache-2.0 option selected.
* bootloader: micro-ecc license for optional bootloader components.

See toolchain/share/licenses/gcc/ for GPLv3 and GCC Runtime Library Exception
3.1 covering eligible compiler runtime code (libgcc and libstdc++). No compiler
is distributed here. See toolchain/share/licenses/picolibc/ for libc notices.
See supplemental.txt for additional BSD attributions and the UBSan notice.
"""

# SPDX BSD-3-Clause for the TLSF allocator and FreeBSD-derived net80211.
# Attribution as identified in the SDK's docs/en/COPYRIGHT.rst.
BSD = """TLSF allocator: Copyright (C) 2006-2016 Matthew Conte.
FreeBSD net80211: Copyright (C) 2004-2008 Sam Leffler, Errno Consulting.
All rights reserved.

Redistribution and use in source and binary forms, with or without
modification, are permitted provided that the following conditions are met:

1. Redistributions of source code must retain the above copyright notice,
   this list of conditions and the following disclaimer.
2. Redistributions in binary form must reproduce the above copyright notice,
   this list of conditions and the following disclaimer in the documentation
   and/or other materials provided with the distribution.
3. Neither the name of the copyright holder nor the names of its contributors
   may be used to endorse or promote products derived from this software
   without specific prior written permission.

THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS"
AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE
ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER OR CONTRIBUTORS BE
LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR
CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF
SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS
INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN
CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE)
ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE
POSSIBILITY OF SUCH DAMAGE.
"""


def _read(root, name):
    file = root / name
    if file.is_symlink() or not file.resolve(strict=True).is_relative_to(root):
        raise ValueError(f"Unexpected source path: {name}")
    data = file.read_bytes()
    if not data or b"\x00" in data:
        raise ValueError(f"Expected text in {name}")
    return data


def _extras(idf):
    head = _read(idf, "components/esp_system/ubsan.c").decode("utf-8").split("\n\n", 1)[0]
    if "SUCH DAMAGE" not in head or not all(line.startswith("//") for line in head.splitlines()):
        raise ValueError("Review changed ESP-IDF UBSan header")
    yield "supplemental.txt", BSD + "\nESP-IDF UBSan runtime notice\n\n" + head + "\n"
    # Keep alternate lwIP file copyright notices, not C implementations.
    base = idf / "components/lwip/lwip/src"
    notices = set()
    for sub in ("api", "core", "netif", "include/lwip", "include/netif"):
        for path in sorted((base / sub).rglob("*")):
            if path.suffix not in (".c", ".h") or not path.is_file():
                continue
            source = _read(idf, path.relative_to(idf)).decode("utf-8", errors="replace")
            for block in re.findall(r"/\*.*?\*/", source[:16000], flags=re.S):
                if "Copyright" in block and "Redistribution" in block and "DAMAGE" in block:
                    notices.add(block)
    if not notices:
        raise ValueError("Review changed lwIP headers")
    yield "lwip-notices.txt", "\n\n".join(sorted(notices)) + "\n"


def collect(dest, idf_path, toolchain=None):
    """Write to a new directory, returning its path. Fail closed if files are missing."""
    dest = Path(dest)
    if dest.exists() or dest.is_symlink():
        raise FileExistsError(dest)
    if not idf_path:
        raise ValueError("Set IDF_PATH to ESP-IDF with initialized submodules")
    if not toolchain:
        compiler = shutil.which("riscv32-esp-elf-gcc")
        if not compiler:
            raise ValueError("Activate ESP-IDF or specify --toolchain /path/to/riscv32-esp-elf")
        toolchain = Path(compiler).resolve().parent.parent
    idf = Path(idf_path).resolve(strict=True)
    tc = Path(toolchain).resolve(strict=True)
    dest.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=dest.parent) as tmp:
        out = Path(tmp) / "notices"
        for root, prefix, names in ((idf, "esp-idf", IDF_FILES), (tc, "toolchain", RUNTIME_FILES)):
            for name in names:
                path = out / prefix / name
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_bytes(_read(root, name))
        for name, text in _extras(idf):
            (out / name).write_bytes(text.encode("utf-8"))
        (out / "README.txt").write_bytes(INDEX.encode("utf-8"))
        out.rename(dest)
    return dest


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("dest", type=Path, help="New notices directory")
    parser.add_argument("--idf-path", default=os.environ.get("IDF_PATH"))
    parser.add_argument("--toolchain", help="ESP GCC root containing bin/ and share/licenses/")
    args = parser.parse_args()
    try:
        print("Collected firmware notices:", collect(args.dest, args.idf_path, args.toolchain))
    except (OSError, ValueError) as exc:
        parser.error(str(exc))


if __name__ == "__main__":
    main()

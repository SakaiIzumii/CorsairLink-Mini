#!/bin/bash
# macOS, Python 3.10+. Do not modify the system interpreter or run as root.
set -euo pipefail
umask 077
cd "$(dirname "$0")"
if [[ ! -f launcher.py || ! -f flash.py || ! -f image.sha256 ]]; then
  echo '请先完整解压 macOS 安装包，再从解压后的文件夹启动。'
  exit 1
fi
envdir="$HOME/.local/share/CorsairLink/usb-5.7.0-nvs-0.4.0"
valid() {
  [[ -x "$1" ]] && "$1" -I -B -c '
from importlib.metadata import version
import esptool, espsecure, serial
from esp_idf_nvs_partition_gen.nvs_partition_gen import NVS, Page
assert esptool.__version__ == "5.7.0" and version("esp-idf-nvs-partition-gen") == "0.4.0"
' >/dev/null 2>&1
}
py="$envdir/bin/python"
if ! valid "$py"; then
  base=""
  for candidate in "$(command -v python3 || true)" /opt/homebrew/bin/python3 /usr/local/bin/python3 /usr/bin/python3; do
    if [[ -x "$candidate" ]] && "$candidate" -I -B -c 'import sys; assert sys.version_info >= (3,10)' >/dev/null 2>&1; then
      base="$candidate"
      break
    fi
  done
  if [[ -z "$base" ]]; then
    echo '需要 Python 3.10 或更新版本。请先安装 Python 3，再重新打开 START.command。'
    exit 1
  fi
  if valid "$base"; then
    py="$base"
  else
    echo '首次使用：联网准备独立 Python 工具环境，不修改系统 Python。'
    mkdir -p "$(dirname "$envdir")"
    "$base" -I -m venv "$envdir"
    "$py" -I -m pip install --disable-pip-version-check esptool==5.7.0 esp-idf-nvs-partition-gen==0.4.0
    valid "$py" || { echo '工具未就绪，请检查网络或 Python 版本。未访问串口。'; exit 1; }
  fi
fi
exec "$py" -I -B -X utf8 -u launcher.py "$@"

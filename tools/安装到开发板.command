#!/bin/bash
# Same command supports --check, --probe and --restore. Never installs in system Python.
set -euo pipefail
umask 077
cd "$(dirname "$0")"
envdir="$HOME/.local/share/CorsairLink/flash-v5.7"
ok() {
  [ -x "$1" ] && "$1" -I -c 'import esptool,espsecure,serial; assert esptool.__version__=="5.7.0"' >/dev/null 2>&1
}
if ok "$envdir/bin/python"; then
  py="$envdir/bin/python"
elif ok "$(command -v python3 || true)"; then
  py="$(command -v python3)"
else
  pybase=""
  for candidate in /opt/homebrew/bin/python3 /usr/local/bin/python3 "$(command -v python3 || true)" /usr/bin/python3; do
    if [ -x "$candidate" ] && "$candidate" -I -c 'import sys; assert sys.version_info >= (3,10)' >/dev/null 2>&1; then
      pybase="$candidate"
      break
    fi
  done
  if [ -z "$pybase" ]; then
    echo "安装器需要 Python 3.10 或更高版本。未访问串口。"
    exit 1
  fi
  echo "正在用户目录准备独立工具环境（首次需可联网，不改系统 Python）。"
  mkdir -p "$(dirname "$envdir")"
  "$pybase" -I -m venv "$envdir"
  py="$envdir/bin/python"
  "$py" -I -m pip install --disable-pip-version-check esptool==5.7.0
  ok "$py" || { echo "工具未就绪，未访问串口。"; exit 1; }
fi
exec "$py" -I flash.py "$@"

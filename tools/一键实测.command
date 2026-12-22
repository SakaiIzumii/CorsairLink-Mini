#!/bin/bash
set -uo pipefail
umask 077
cd "$(dirname "$0")" || exit 1
export PYTHONDONTWRITEBYTECODE=1
for py in /opt/homebrew/bin/python3 /usr/local/bin/python3 "$(command -v python3 || true)" /usr/bin/python3; do
  if [ -x "$py" ] && "$py" -I -B -c 'import sys; assert sys.version_info >= (3,9)' >/dev/null 2>&1; then
    /usr/bin/caffeinate -i "$py" -I -B -u bench/sweep.py "$@"
    rc=$?
    if [ "$rc" -ne 0 ] && [ -t 0 ]; then read -rp "回车关闭…" _; fi
    exit "$rc"
  fi
done
echo "请先安装 Python 3.9 或以上版本。"
if [ -t 0 ]; then read -rp "回车关闭…" _; fi
exit 1

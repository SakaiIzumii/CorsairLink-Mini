#!/bin/bash
set -euo pipefail
cd "$(dirname "$0")"
for py in /opt/homebrew/bin/python3 /usr/local/bin/python3 "$(command -v python3 || true)" /usr/bin/python3; do
  if [ -x "$py" ] && "$py" -I -c 'import sys; assert sys.version_info >= (3,9)' >/dev/null 2>&1; then
    exec "$py" -I bench/bench.py "$@"
  fi
done
echo "双端测试需要 Python 3.9 或更高版本。"
exit 1

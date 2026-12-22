#!/bin/bash
set -euo pipefail
cd "$(dirname "$0")"
exec ./安装到开发板.command --listen "$@"

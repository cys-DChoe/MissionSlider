#!/bin/bash
# Mission Slider 업데이트 — 최신 코드를 받아서 다시 설치함 (설정 파일은 그대로)
set -euo pipefail
cd "$(dirname "$0")"
git pull --ff-only
./install.sh

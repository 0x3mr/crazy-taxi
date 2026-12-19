#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/../.."
[[ $# == 2 ]] || { echo 'Usage: validate.sh REFERENCE CANDIDATE' >&2; exit 2; }
python3 tests/validate_results.py "$1" "$2"

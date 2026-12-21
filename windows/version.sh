#!/usr/bin/env bash
# Keep the established four-component numeric Windows version interface.
set -euo pipefail
exec bash "$(dirname "$0")/../scripts/version.sh" --windows

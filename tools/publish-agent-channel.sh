#!/usr/bin/env bash
# Retired entry point kept so old automation fails with an actionable message.
set -euo pipefail

echo "error: this legacy Agent channel publisher is disabled." >&2
echo "       Use import-agent-release.py --remote-only, sign the API manifest, and run" >&2
echo "       publish-static-release.py without --nro. See docs/release-process.md." >&2
exit 2

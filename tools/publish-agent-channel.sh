#!/usr/bin/env bash
# Publish a signed acnh-agent release to the remote update channel without changing the Manager
# NRO, Agent release lock, embedded data/, or APP_VERSION.
set -euo pipefail

echo "error: the legacy Gitee Agent channel publisher is disabled after 2.4.6." >&2
echo "       Release the Agent, rebuild the API manifest, and use publish-static-release.py." >&2
exit 2

repo_dir="$(cd "$(dirname "$0")/.." && pwd)"
workspace_dir="$(cd "${repo_dir}/../.." && pwd)"
agent_dir="${ACNH_AGENT_DIR:-${workspace_dir}/src/acnh-agent}"
original_npdm="${workspace_dir}/dump/acnh-3.0.3/exefs/main.npdm"
signing_key="${ACNH_MANAGER_SIGNING_KEY:-${HOME}/.switch/acnh-manager-signing-key.pem}"
ed25519_signing_key="${ACNH_SIGNING_KEY:-${HOME}/.switch/acnh-signing-key.pem}"

while [ $# -gt 0 ]; do
    case "$1" in
        --agent-dir) agent_dir="$2"; shift ;;
        --original-npdm) original_npdm="$2"; shift ;;
        --key) signing_key="$2"; shift ;;
        --ed25519-key) ed25519_signing_key="$2"; shift ;;
        -h|--help)
            sed -n '2,8p' "$0"
            exit 0
            ;;
        *)
            echo "unknown option: $1" >&2
            exit 2
            ;;
    esac
    shift
done

agent_dir="$(cd "${agent_dir}" && pwd)"
workspace_dir="$(cd "${workspace_dir}" && pwd)"

echo "=== preflight ==="
if [ -n "$(git -C "${repo_dir}" status --porcelain)" ]; then
    echo "error: acnh-manager working tree must be clean before publishing the Agent channel" >&2
    exit 2
fi
if [ -n "$(git -C "${agent_dir}" status --porcelain)" ]; then
    echo "error: acnh-agent working tree must be clean" >&2
    exit 2
fi
[ -f "${original_npdm}" ] || {
    echo "error: original main.npdm not found: ${original_npdm}" >&2
    exit 2
}
[ -f "${signing_key}" ] || {
    echo "error: legacy Manager signing key not found: ${signing_key}" >&2
    exit 2
}
[ -f "${ed25519_signing_key}" ] || {
    echo "error: Ed25519 signing key not found: ${ed25519_signing_key}" >&2
    exit 2
}

release_dir="${agent_dir}/dist/acnh-3.0.3-verified"
for file in subsdk9 version.json release.json release.json.sig; do
    [ -f "${release_dir}/${file}" ] || {
        echo "error: missing Agent release artifact: ${release_dir}/${file}" >&2
        exit 2
    }
done
agent_version="$(python3 -c \
    'import json,sys; print(json.load(open(sys.argv[1]))["agentVersion"])' \
    "${release_dir}/version.json")"
artifact_commit="$(python3 -c \
    'import json,sys; print(json.load(open(sys.argv[1]))["commitFull"])' \
    "${release_dir}/release.json")"
artifact_tag="$(python3 -c \
    'import json,sys; print(json.load(open(sys.argv[1]))["tag"])' \
    "${release_dir}/release.json")"
expected_tag="release-${agent_version}"
tag_commit="$(git -C "${agent_dir}" rev-parse "${artifact_tag}^{commit}" 2>/dev/null || true)"
if [ "${artifact_tag}" != "${expected_tag}" ] || [ "${tag_commit}" != "${artifact_commit}" ]; then
    echo "error: Agent artifacts do not belong to ${expected_tag} (${artifact_commit})" >&2
    exit 2
fi
python3 - "${release_dir}/version.json" "${agent_version}" <<'PY'
import json
import sys

version = json.load(open(sys.argv[1], encoding="utf-8"))
expected = sys.argv[2]
if version.get("agentVersion") != expected:
    raise SystemExit("error: Agent version sidecar does not match the artifact")
if version.get("buildChannel") != "release" or version.get("dirty") is not False:
    raise SystemExit("error: Agent artifact is not a clean release build")
if version.get("buildFlags") != 262:
    raise SystemExit("error: Agent artifact must use release buildFlags=262")
PY

app_version="$(sed -n 's/^APP_VERSION[[:space:]]*:=[[:space:]]*//p' \
    "${repo_dir}/Makefile" | head -1 | tr -d '[:space:]')"
[ -n "${app_version}" ] || {
    echo "error: APP_VERSION not found in Makefile" >&2
    exit 2
}
manager_nro="${repo_dir}/packaging/nro/acnh-manager-${app_version}.nro"
[ -f "${manager_nro}" ] || {
    echo "error: current Manager NRO not found: ${manager_nro}" >&2
    exit 2
}

echo "agent:   ${artifact_tag} @ ${artifact_commit:0:12}"
echo "manager: ${app_version} (NRO and embedded payload stay unchanged)"

stage="$(mktemp -d "${repo_dir}/build/scratch/agent-channel.XXXXXX")"
mkdir -p "${stage}/npdm"
python3 "${agent_dir}/tools/make-minimal-npdm.py" \
    --input "${original_npdm}" --outdir "${stage}/npdm" | tail -5

echo
echo "=== import remote Agent channel ==="
python3 "${repo_dir}/tools/import-agent-release.py" \
    --nso "${release_dir}/subsdk9" \
    --npdm "${stage}/npdm/main.npdm" \
    --version-json "${release_dir}/version.json" \
    --release-json "${release_dir}/release.json" \
    --release-signature "${release_dir}/release.json.sig" \
    --original-npdm "${original_npdm}" \
    --remote-only

echo
echo "=== dual-sign served manifest ==="
python3 "${repo_dir}/tools/sign-manifest.py" \
    --key "${signing_key}" \
    --ed25519-key "${ed25519_signing_key}"

echo
echo "=== verify remote channel and embedded Manager 2.4 payload ==="
python3 "${repo_dir}/tools/verify-release.py" --nro "${manager_nro}"

echo
echo "Agent ${agent_version} is ready for the existing Manager ${app_version}."
echo "Commit packaging/agent/${agent_version}/, agent-manifest.json and both signatures, then push."

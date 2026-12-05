#!/bin/bash
# Prints an installation token of the GitHub App MIRROR_APP_CLIENT_ID for REPO, signed with the PEM
# key MIRROR_APP_PRIVATE_KEY. The token expires after an hour.
# Usage: app-token.sh REPO
set -euo pipefail
repo=${1:?repository required}
: "${MIRROR_APP_CLIENT_ID:?client ID required}" "${MIRROR_APP_PRIVATE_KEY:?private key required}"
base64url() { openssl base64 -A | tr '+/' '-_' | tr -d '='; }
now=$(date +%s)
header=$(printf '{"alg":"RS256","typ":"JWT"}' | base64url)
payload=$(printf '{"iat":%d,"exp":%d,"iss":"%s"}' $((now - 60)) $((now + 540)) "$MIRROR_APP_CLIENT_ID" | base64url)
signature=$(printf '%s.%s' "$header" "$payload" |
    openssl dgst -sha256 -sign <(printf '%s\n' "$MIRROR_APP_PRIVATE_KEY") -binary | base64url)
jwt="$header.$payload.$signature"
api() {
    curl -fsS --retry 5 --retry-all-errors -H "Authorization: Bearer $jwt" \
        -H "Accept: application/vnd.github+json" "$@"
}
installation=$(api "https://api.github.com/repos/$repo/installation" | jq -r .id)
api -X POST --data "{\"repositories\": [\"${repo#*/}\"]}" \
    "https://api.github.com/app/installations/$installation/access_tokens" | jq -r .token

#!/bin/sh
# Keeps a Cloudflare API token for this site in the macOS Keychain and hands it
# to wrangler. The token is never written to a file, printed, or passed as a
# command-line argument.
#
#   scripts/cf-token.sh set             paste a token (hidden), then check it
#   scripts/cf-token.sh status          is one stored?
#   scripts/cf-token.sh wrangler ...    run wrangler with it
#   scripts/cf-token.sh remove          delete it from the Keychain
#
# Anything running as you can use a stored token through this script, so give
# it as few permissions as possible and set an expiry date.
# wrangler runs in the website-c2o folder: give file paths from there, or in full.
set -eu
set +x

SERVICE=c2o-cloudflare-api-token
cd "$(dirname "$0")/.."

usage() {
	echo "Usage: cf-token.sh set | status | remove | wrangler <arguments>" >&2
	exit 2
}

stored() {
	security find-generic-password -a "$USER" -s "$SERVICE" >/dev/null 2>&1
}

with_token() {
	if ! stored; then
		echo "No token stored. Run: scripts/cf-token.sh set" >&2
		exit 1
	fi
	CLOUDFLARE_API_TOKEN=$(security find-generic-password -a "$USER" -s "$SERVICE" -w)
	# Empty would make wrangler fall back to some other login.
	if [ -z "$CLOUDFLARE_API_TOKEN" ]; then
		echo "The stored token is empty. Run: scripts/cf-token.sh set" >&2
		exit 1
	fi
	export CLOUDFLARE_API_TOKEN
	# Keep secrets out of wrangler's debug logs.
	export WRANGLER_LOG_SANITIZE=true
	exec npx --no-install wrangler "$@"
}

case "${1:-}" in
set)
	cat <<'TEXT'
Create a token at https://dash.cloudflare.com/?to=/:account/api-tokens
  1. Create Token, then the "Edit Cloudflare Workers" permissions.
  2. Limit it to the one account that holds getc2o.com, and to that zone.
  3. Set an expiry date.
macOS will now ask for "password data": that means the token.
Paste the token (Cmd+V) and press Return, then paste it again and press
Return. Nothing appears on screen while you paste.
TEXT
	# -w last, with no value: `security` asks for it without echoing it.
	security add-generic-password -U -a "$USER" -s "$SERVICE" -l "C2O Cloudflare API token" -w
	# Real tokens are far longer; this catches an empty or half-pasted entry.
	length=$(security find-generic-password -a "$USER" -s "$SERVICE" -w | tr -d '\n' | wc -c)
	if [ "$length" -lt 20 ]; then
		security delete-generic-password -a "$USER" -s "$SERVICE" >/dev/null
		echo "Nothing was saved: the entry was empty or too short. Copy the token, then run: scripts/cf-token.sh set" >&2
		exit 1
	fi
	echo "Stored in the Keychain. Checking it with Cloudflare:"
	with_token whoami
	;;
status)
	if stored; then echo "A token is stored in the Keychain."; else echo "No token stored."; fi
	;;
remove)
	security delete-generic-password -a "$USER" -s "$SERVICE" >/dev/null
	echo "Removed. Also revoke it in the Cloudflare dashboard if it is no longer needed."
	;;
wrangler)
	shift
	[ $# -gt 0 ] || usage
	# `wrangler auth token` prints the credential it is using.
	for argument in "$@"; do
		if [ "$argument" = auth ]; then
			echo "Refused: 'wrangler auth' would print the token." >&2
			exit 1
		fi
	done
	with_token "$@"
	;;
*)
	usage
	;;
esac

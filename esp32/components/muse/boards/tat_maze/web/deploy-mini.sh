#!/usr/bin/env bash
# Deploy Virtual P1 static bundle to Mac Mini tailnet-only service (:3345).
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
MINI_HOST="${MINI_HOST:-davechow@100.101.43.126}"
REMOTE_DIR="/Users/davechow/Projects/p1-simulator"
PLIST_NAME="com.wassup.p1-simulator.plist"

"$SCRIPT_DIR/build.sh"

echo "=== Syncing bundle to $MINI_HOST:$REMOTE_DIR ==="
ssh "$MINI_HOST" "mkdir -p '$REMOTE_DIR/dist'"
rsync -av --delete "$SCRIPT_DIR/dist/" "$MINI_HOST:$REMOTE_DIR/dist/"
scp "$SCRIPT_DIR/mini/server.py" "$MINI_HOST:$REMOTE_DIR/server.py"
scp "$SCRIPT_DIR/mini/$PLIST_NAME" "$MINI_HOST:/Users/davechow/Library/LaunchAgents/$PLIST_NAME"

echo "=== Reloading launchd com.wassup.p1-simulator ==="
ssh "$MINI_HOST" "chmod +x '$REMOTE_DIR/server.py' && \
    UID_NUM=\$(id -u) && \
    launchctl bootout gui/\$UID_NUM/com.wassup.p1-simulator 2>/dev/null || true && \
    launchctl bootstrap gui/\$UID_NUM '/Users/davechow/Library/LaunchAgents/$PLIST_NAME' && \
    sleep 1 && \
    lsof -iTCP:3345 -sTCP:LISTEN -n -P"

echo "=== Verifying tailnet health and WASM MIME ==="
curl -sf http://100.101.43.126:3345/health
curl -sfI http://100.101.43.126:3345/tat_wasm.wasm | grep -iE 'HTTP/|content-type:'

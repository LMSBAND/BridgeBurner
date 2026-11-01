#!/bin/bash
# Bridge Burner - Linux launcher
#   ./run.sh        run the server in this terminal (opens your browser)
#   ./run.sh --app  start the server in the background if needed and open an app window
APP_DIR="$(cd "$(dirname "$(readlink -f "${BASH_SOURCE[0]}")")" && pwd)"
cd "$APP_DIR"
URL="http://localhost:8000"

if [ ! -x .venv/bin/python ]; then
    echo "Bridge Burner has not been set up yet. Running setup..."
    ./setup.sh || exit 1
fi

if [ "$1" != "--app" ]; then
    echo "Starting Bridge Burner..."
    exec .venv/bin/python backend/main.py
fi

# App mode: background server + standalone window
LOG_DIR="${XDG_STATE_HOME:-$HOME/.local/state}/bridgeburner"
mkdir -p "$LOG_DIR"
if ! curl -s -o /dev/null "$URL/health"; then
    BRIDGEBURNER_NO_BROWSER=1 setsid nohup .venv/bin/python backend/main.py >"$LOG_DIR/server.log" 2>&1 < /dev/null &
    for _ in $(seq 1 40); do
        curl -s -o /dev/null "$URL/health" && break
        sleep 0.25
    done
fi

for browser in google-chrome chromium chromium-browser brave-browser microsoft-edge; do
    if command -v "$browser" >/dev/null; then
        exec "$browser" --app="$URL" --class=BridgeBurner
    fi
done
exec xdg-open "$URL"

#!/usr/bin/env bash
# Watches niri's event stream for overview toggles that did NOT come from the
# Mod+O helper (niri's built-in top-left hot corner calls toggle_overview()
# internally). For those, it shows the glitch overlay without toggling again.
set -u

HELPER="$HOME/CODE/ChapanNiri/niri/overview-glitch"
MARKER="${XDG_RUNTIME_DIR:-/tmp}/niri-overview-glitch.marker"

run_overlay() {
    # Skip events caused by our own Mod+O helper (it writes a fresh marker).
    if [ -f "$MARKER" ]; then
        local now mtime
        now=$(date +%s)
        mtime=$(stat -c %Y "$MARKER")
        if [ $((now - mtime)) -lt 2 ]; then
            return
        fi
    fi
    "$HELPER" --overlay-only &
}

while true; do
    # The first OverviewOpenedOrClosed event is the initial state replication
    # sent when the stream connects, so it is skipped to avoid a false glitch.
    first=1
    niri msg -j event-stream 2>/dev/null \
        | jq --unbuffered -c 'select(has("OverviewOpenedOrClosed"))' \
        | while read -r _; do
            if [ "$first" -eq 1 ]; then
                first=0
                continue
            fi
            run_overlay
        done
    # If the event stream dies (e.g. niri restarts), reconnect after a pause.
    sleep 1
done

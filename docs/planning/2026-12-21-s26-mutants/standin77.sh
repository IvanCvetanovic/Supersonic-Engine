#!/bin/bash
# A stand-in for net_peer_host that is NOT CHECKED (exit 77) only for a process asked for the `wifi` link, and the real program for every other: tools/verify-net-udp.sh must then end 77 naming the lossy
# pair, and not say that every pair agreed (the review of S26 round 3: a 77 after the first pair was swallowed). REAL names the program (default: the mutation worktree's).
if [ "$SUPERSONIC_NET_LINK" = wifi ]; then
    echo "[NetPeer] NOT CHECKED: no UDP socket on 127.0.0.1 here (stand-in). This is not a pass."
    exit 77
fi
exec "${REAL:-/tmp/w5-mut-s26/build/tests/net_peer_host}" "$@"

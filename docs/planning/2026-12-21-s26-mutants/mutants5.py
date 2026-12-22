# S26 round 3, REVIEW PASS: the mutants of what the review's fixes changed or added (ids v01 to v37).
# Each is ONE textual replacement in ONE file (or `edits`: several that must each occur once); mutate.py checks that `old` occurs exactly once.
# `suites` are the ctest binaries run from the worktree's root; `build` the targets built when they are not the suites; `cmds` the commands run after them, as (command, expected exit status): a command that
# ends with another status kills the mutant (the two-process script, test_netsock in a network namespace with the loopback down, and one with the loopback up that binds any address).
# Run: S26_MUTANTS=mutants5 S26_MUT_OUT=<evidence folder> python3 mutate.py all     (in /tmp/w5-mut-s26, a scratch worktree of the commit under test)
NETF = "src/core/net/"
RC = NETF + "ReliableChannel.cpp"
HS = NETF + "Handshake.cpp"
UT = NETF + "UdpTransport.cpp"
LS = NETF + "LockstepSession.cpp"
LK = NETF + "LinkSimulator.cpp"
NS = "tests/test_netsock.cpp"
NP = "tests/test_netproof.cpp"
NW = "tests/test_netwire.cpp"
NH = "tests/net_peer_host.cpp"
SC = "tools/verify-net-udp.sh"
SOCK = ["test_netsock"]
PROOF = ["test_netproof"]
WIRE = ["test_netwire"]
HOST = "build/tests/net_peer_host"
MUT = "docs/planning/2026-12-21-s26-mutants"
SCRIPT = ("bash tools/verify-net-udp.sh --exe " + HOST, 0)
SCRIPT_STANDIN = ("REAL=/tmp/w5-mut-s26/" + HOST + " bash tools/verify-net-udp.sh --exe " + MUT + "/standin77.sh", 77)
LO_DOWN = ("unshare -n build/tests/test_netsock", 77)
NONLOCAL = ("unshare -n sh -c 'python3 " + MUT + "/lo_up.py && sysctl -qw net.ipv4.ip_nonlocal_bind=1 && build/tests/test_netsock'", 77)
SCRIPT_LO_DOWN = ("unshare -n bash tools/verify-net-udp.sh --exe " + HOST, 77)

MUTANTS = [
    # ---- the channel's held message
    dict(id="v01", name="the held copy behind the next expected number is not erased", file=RC, old="            m_early.erase(m_early.begin(), m_early.lower_bound(m_expected));\n", new="", suites=SOCK),
    dict(id="v02", name="the drain of held messages ignores the owner's queue bound", file=RC, old=" && m_ready.size() < kMaxReady) {\n                deliver(m_early.begin()->second);", new=") {\n                deliver(m_early.begin()->second);", suites=SOCK),
    dict(id="v03", name="the erase takes the copy under the next expected number too", file=RC, old="m_early.erase(m_early.begin(), m_early.lower_bound(m_expected));", new="m_early.erase(m_early.begin(), m_early.lower_bound(m_expected + 1));", suites=SOCK),
    dict(id="v04", name="the erase takes the FUTURE copies and keeps the stale ones", file=RC, old="m_early.erase(m_early.begin(), m_early.lower_bound(m_expected));", new="m_early.erase(m_early.lower_bound(m_expected), m_early.end());", suites=SOCK),
    # ---- the handshake's beginning and its Start
    dict(id="v05", name="the host says Start into a joiner's full window", file=HS, old="    for (const auto& j : m_joiners)\n        if (!j->rejected && j->channel->Unacked() >= ReliableChannel::kWindow) return;\n", new="", suites=SOCK),
    dict(id="v06", name="a window of 31 is full for the Start (off by one the other way)", file=HS, old="j->channel->Unacked() >= ReliableChannel::kWindow) return;", new="j->channel->Unacked() >= ReliableChannel::kWindow - 1) return;", suites=SOCK),
    dict(id="v07", name="a joiner that was turned away counts in the Start's window check", file=HS, old="        if (!j->rejected && j->channel->Unacked() >= ReliableChannel::kWindow) return;", new="        if (j->channel->Unacked() >= ReliableChannel::kWindow) return;", suites=SOCK),
    dict(id="v08", name="a channel begins with any message that reads as a handshake message", file=HS, old=" || first.type != HandshakeType::Hello) {", new=") {", suites=SOCK),
    dict(id="v09", name="a channel begins with a message that is not read at all (the default is a Hello)", file=HS, old="!DecodeHandshakeMessage(packet.messages[0].data(), packet.messages[0].size(), first) || first.type != HandshakeType::Hello) {", new="false) {", suites=SOCK),
    dict(id="v10", name="a stranger's first message that is not a Hello is not counted as ignored", file=HS, old="        !DecodeHandshakeMessage(packet.messages[0].data(), packet.messages[0].size(), first) || first.type != HandshakeType::Hello) {\n        ++m_ignored;\n        return;", new="        !DecodeHandshakeMessage(packet.messages[0].data(), packet.messages[0].size(), first) || first.type != HandshakeType::Hello) {\n        return;", suites=SOCK),
    # ---- the proof's link
    dict(id="v11", name="every machine's demux reads the raw endpoint and not its LinkSimulator (s01)", file=NP, old="m->demux = std::make_unique<TransportDemux>(*m->link);", new="m->demux = std::make_unique<TransportDemux>(*m->end);", suites=PROOF),
    dict(id="v12", name="over real UDP the wire is the raw socket and not the simulator (s02)", file=NP, old="            m->wire = m->link.get();", new="            m->wire = m->udp.get();", suites=PROOF),
    dict(id="v13", name="a preset that damages datagrams is not held to damage any", file=NP, old="if (damages) CHECK_MSG(damaged > 0, ", new="if (damages) CHECK_MSG(true || damaged > 0, ", suites=PROOF),
    dict(id="v14", name="a link that never loses, duplicates or reorders (Chance is false)", file=LK, old="    return draw % kPpm < ppm;", new="    (void)draw;\n    (void)ppm;\n    return false;", suites=PROOF),
    # ---- the two-process run
    dict(id="v15", name="two processes swap players 0 and 1 at tick 60 in the session's compose (the shared defect the old script passed)", file=LS, old="        Input::TickInput input = m_compose ? m_compose(m_floor, payloads) : Input::TickInput{};", new="        if (m_floor == 60 && players >= 2) std::swap(payloads[0], payloads[1]);\n        Input::TickInput input = m_compose ? m_compose(m_floor, payloads) : Input::TickInput{};", suites=PROOF, build=["test_netproof", "net_peer_host"], cmds=[SCRIPT], run_all=True),
    dict(id="v16", name="net_peer_host ignores SUPERSONIC_NET_LINK", file=NH, old='const std::string preset = envText("SUPERSONIC_NET_LINK");', new='const std::string preset = "";', suites=[], build=["net_peer_host"], cmds=[SCRIPT]),
    dict(id="v17", name="net_peer_host reports no damage by its link", file=NH, old="linkDamaged = l.droppedMtu + l.droppedBurst + l.droppedLoss + l.droppedBandwidth + l.duplicated + l.reordered;", new="linkDamaged = 0;", suites=[], build=["net_peer_host"], cmds=[SCRIPT]),
    dict(id="v18", name="net_peer_host takes a port over 65535 (it wraps to 0)", file=NH, old='envNumber("SUPERSONIC_NET_PORT", 0, 65535)', new='envNumber("SUPERSONIC_NET_PORT", 0)', suites=[], build=["net_peer_host"], cmds=[SCRIPT]),
    dict(id="v19", name="net_peer_host does not read SUPERSONIC_NET_DELAY", file=NH, old="const uint32_t inputDelay = s.forcedDelay != 0 ? s.forcedDelay : SuggestInputDelay(hr.rttMicros, hr.jitterMicros, kTickMicros);", new="const uint32_t inputDelay = SuggestInputDelay(hr.rttMicros, hr.jitterMicros, kTickMicros) + (s.forcedDelay != 0 ? 0 : 0);", suites=[], build=["net_peer_host"], cmds=[SCRIPT]),
    dict(id="v20", name="net_peer_host does not probe its own loopback", file=NH, old="    if (bind.host == kLoopbackHost) {\n        const uint8_t probe = 0x5A;", new="    if (false) {\n        const uint8_t probe = 0x5A;", suites=[], build=["net_peer_host"], cmds=[SCRIPT_LO_DOWN]),
    dict(id="v21", name="the script ends 0 after a pair that did not run", file=SC, old='if [ "$NOT_CHECKED" -ne 0 ]; then echo "tools/verify-net-udp.sh: NOT CHECKED, these pairs did not run (no UDP socket for them here):$NOT_RUN. The pairs that did run agreed; this is not a pass." >&2; exit 77; fi', new=":", suites=[], build=["net_peer_host"], cmds=[SCRIPT_STANDIN]),
    dict(id="v22", name="the oracle's judge accepts every trail", file=SC, old='    local d; d="$(trail_digest "$1")"\n', new='    local d; d="$ORACLE_DIGEST"\n', suites=[], build=["net_peer_host"], cmds=[SCRIPT]),
    dict(id="v23", name="the oracle's digest is not folded over all eight bytes of a hash", file=SC, old="for ((b = 0; b < 8; b++)); do h=", new="for ((b = 0; b < 7; b++)); do h=", suites=[], build=["net_peer_host"], cmds=[SCRIPT]),
    dict(id="v24", name="a pair over a link need not have damaged anything", file=SC, old='    if [ "$link" != none ] && [ "$(damage_total "$@")" -eq 0 ]; then problems="${problems}the link damaged no datagram in the whole run (a link that does nothing is no link); "; fi\n', new="", suites=[], build=["net_peer_host"], cmds=[SCRIPT]),
    dict(id="v25", name="the processes inherit the caller's SUPERSONIC_NET_ variables", file=SC, old='( env "${UNSET[@]}" $assignments ', new='( env $assignments ', suites=[], build=["net_peer_host"], cmds=[SCRIPT]),
    dict(id="v26", name="the plain pair does not check the input delay it was told", file=SC, old="grep -q '^\\[NetPeer\\] role=.* inputDelay=2 ' \"$log\" || ", new="true || ", suites=[], build=["net_peer_host"], cmds=[SCRIPT]),
    # ---- the socket cases
    dict(id="v27", name="an Open whose bind failed keeps its socket (the destructor closes nothing)", file=UT,
         edits=[('!= 0) return fail("could not bind "', '!= 0) return (transport->m_socket = -1, fail("could not bind "'), ('Describe(SocketErrno()));\n    if (!LocalOf(', 'Describe(SocketErrno())));\n    if (!LocalOf(')], suites=SOCK),
    dict(id="v28", name="the socket cases do not ask whether a datagram reaches the loopback", file=NS, old="    if (const std::string& why = loopbackProbe(); !why.empty()) {", new="    if (const std::string& why = loopbackProbe(); false && !why.empty()) {", suites=[], build=["test_netsock"], cmds=[LO_DOWN]),
    dict(id="v29", name="a bind of an address that is not the machine's that succeeds is a failure again", file=NS, old="    if (foreign != nullptr) {", new="    if (false) {", suites=[], build=["test_netsock"], cmds=[NONLOCAL]),
    # ---- the no-socket scan
    dict(id="v30", name="`sendto` is not a socket token", file=NW, old='"sendto", "recvfrom", "sockaddr"', new='"recvfrom", "sockaddr"', suites=WIRE),
    dict(id="v31", name="`<windows.h>` is anybody's", file=NW, old=', "<atomic>", "<windows.h>"};', new=', "<atomic>"};', suites=WIRE),
    dict(id="v32", name="the transport's file may name no socket token but the word", file=NW, old='    if (file == "UdpTransport.cpp") return socketTokens();', new='    if (file == "UdpTransport.cpp") return {"socket"};', suites=WIRE),
    dict(id="v33", name="the clock's file may name a socket token", file=NW, old='    if (file == "WallTime.cpp") return {"chrono", "steady_clock", "sleep", "this_thread", "<thread>"};', new='    if (file == "WallTime.cpp") return {"chrono", "steady_clock", "sleep", "this_thread", "<thread>", "sendto"};', suites=WIRE),
    dict(id="v34", name="a socket token in a comment is code", file=NW, old='        if (text.compare(i, 2, "//") == 0) {\n            while (i < text.size() && text[i] != \'\\n\') ++i;', new='        if (text.compare(i, 2, "//") == 0 && false) {\n            while (i < text.size() && text[i] != \'\\n\') ++i;', suites=WIRE),
]

# S26 round 2, REVIEW PASS: the mutants of what the review pass changed or held (the echo's stamp bound, the sync interval's edge, a doubled sync, the reorder counter with no delay, the link's
# pump cadence, a clock that was reset). Ids: r = review pass. Each is ONE textual replacement in ONE file; mutate.py checks that `old` occurs exactly once.
# Run: S26_MUTANTS=mutants3 S26_MUT_OUT=<evidence folder> python3 mutate.py all     (in /tmp/w5-mut-s26, a scratch worktree of the commit under test)
NETF = "src/core/net/"
LS = NETF + "LinkSimulator.cpp"
NC = NETF + "NetClock.cpp"
LK = NETF + "LockstepSession.cpp"
SUITES = ["test_netlink"]

ECHO_OLD = "if (packet.sentAt <= NetClock::kMaxMicros && (!peer.hasEcho || packet.sentAt > peer.echoSentAt)) {"

MUTANTS = [
    dict(id="r01", name="a sync stamp past NetClock::kMaxMicros may be the echo (one stamp of 2^64 - 1 pins the echo for ever)", file=LK,
         old=ECHO_OLD, new="if (!peer.hasEcho || packet.sentAt > peer.echoSentAt) {"),
    dict(id="r02", name="a stamp of exactly kMaxMicros is not a time", file=LK,
         old=ECHO_OLD, new="if (packet.sentAt < NetClock::kMaxMicros && (!peer.hasEcho || packet.sentAt > peer.echoSentAt)) {"),
    dict(id="r03", name="a stamp one past kMaxMicros is a time", file=LK,
         old=ECHO_OLD, new="if (packet.sentAt <= NetClock::kMaxMicros + 1 && (!peer.hasEcho || packet.sentAt > peer.echoSentAt)) {"),
    dict(id="r04", name="a doubled sync moves the echo's receive time to its copy's arrival", file=LK,
         old="(!peer.hasEcho || packet.sentAt > peer.echoSentAt)", new="(!peer.hasEcho || packet.sentAt >= peer.echoSentAt)"),
    dict(id="r05", name="the sync interval is exclusive (a sync one microsecond late)", file=LK,
         old="quiet >= m_config.syncMicros", new="quiet > m_config.syncMicros"),
    dict(id="r06", name="a reorder chance with no reorder delay is not counted", file=LS,
         old="        delay = saturatingAdd(delay, m_profile.reorderDelayMicros);\n        ++m_link.reordered;\n",
         new="        delay = saturatingAdd(delay, m_profile.reorderDelayMicros);\n        if (m_profile.reorderDelayMicros != 0) ++m_link.reordered;\n"),
    dict(id="r07", name="Reset takes the counters of accepted and refused samples back", file=NC,
         old="void NetClock::Reset() {\n    m_ring = {};\n", new="void NetClock::Reset() {\n    m_accepted = 0;\n    m_refused = 0;\n    m_ring = {};\n"),
    dict(id="r08", name="a link is not pumped by the Send that held a datagram (only Receive pumps)", file=LS,
         old="        hold(saturatingAdd(leaves, saturatingAdd(m_profile.latencyMicros, upTo(drawCopyJitter, m_profile.jitterMicros))), to, data, size);\n    }\n    Pump();\n    return true;\n",
         new="        hold(saturatingAdd(leaves, saturatingAdd(m_profile.latencyMicros, upTo(drawCopyJitter, m_profile.jitterMicros))), to, data, size);\n    }\n    return true;\n"),
    dict(id="r09", name="a Send pumps first, even for a datagram the link then drops", file=LS,
         old="    if (m_profile.mtuBytes != 0 && size > m_profile.mtuBytes) {\n        ++m_link.droppedMtu;\n        return true;\n    }\n",
         new="    Pump();\n    if (m_profile.mtuBytes != 0 && size > m_profile.mtuBytes) {\n        ++m_link.droppedMtu;\n        return true;\n    }\n"),
    dict(id="r10", name="Receive does not pump the link first", file=LS,
         old="bool LinkSimulator::Receive(Datagram& out) {\n    Pump();\n", new="bool LinkSimulator::Receive(Datagram& out) {\n"),
]

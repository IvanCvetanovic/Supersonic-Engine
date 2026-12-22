# S26 round 3 (steps 5 and 6): the mutants of the UDP transport, the wall clock, the reliable packet and channel, the demultiplexer, the handshake and the proof's glue.
# Ids: u = round 3. Each is ONE textual replacement in ONE file (or `edits`: several that must each occur once); mutate.py checks that `old` occurs exactly once.
# Run: S26_MUTANTS=mutants4 S26_MUT_OUT=<evidence folder> python3 mutate.py all     (in /tmp/w5-mut-s26, a scratch worktree of the commit under test)
NETF = "src/core/net/"
RP = NETF + "ReliablePacket.cpp"
RC = NETF + "ReliableChannel.cpp"
DM = NETF + "TransportDemux.cpp"
HS = NETF + "Handshake.cpp"
UT = NETF + "UdpTransport.cpp"
WT = NETF + "WallTime.cpp"
NP = "tests/NetPeer.hpp"
SOCK = ["test_netsock"]
PROOF = ["test_netproof"]
SUITES = SOCK

MUTANTS = [
    # ---- the reliable packet
    dict(id="u01", name="a varint of exactly 128 is sized as one byte", file=RP, old="    while (value >= 0x80) {\n        value >>= 7;\n        ++bytes;", new="    while (value > 0x80) {\n        value >>= 7;\n        ++bytes;"),
    dict(id="u02", name="the numbers of a packet may end ON 2^62 (one past what is held)", file=RP, old="first + count <= kMaxReliableNumber", new="first + count <= kMaxReliableNumber + 1"),
    dict(id="u03", name="an ack of 2^62 is encoded", file=RP, old="    if (packet.ack >= kMaxReliableNumber) return false;\n", new=""),
    dict(id="u04", name="a packet of 33 messages decodes", file=RP, old="count > kMaxReliableMessages) return DecodeStatus::Malformed;", new="count > kMaxReliableMessages + 1) return DecodeStatus::Malformed;"),
    dict(id="u05", name="a message length over 1024 is allocated and read", file=RP, old="if (r.Failed() || length > kMaxReliableMessageBytes) return DecodeStatus::Malformed;", new="if (r.Failed()) return DecodeStatus::Malformed;"),
    dict(id="u06", name="bytes left after the packet are not refused", file=RP, old="    if (!r.FinishedCleanly()) return DecodeStatus::Malformed;\n    out = std::move(packet);", new="    out = std::move(packet);"),
    dict(id="u07", name="the seal ignores the protocol id on the way in", file=RP, old="    if (Crc32(data, bodySize, protocolId) != stored) return DecodeStatus::BadChecksum;\n    return DecodeReliableBody", new="    if (Crc32(data, bodySize, protocolId * 0) != stored) return DecodeStatus::BadChecksum;\n    return DecodeReliableBody"),
    dict(id="u08", name="a first number with no messages is encoded", file=RP, old="        if (packet.firstSeq != 0) return false;   // there is no first message to number\n", new=""),
    dict(id="u09", name="the decoder does not check the kind", file=RP, old="    if (r.ReadBits(4) != kKindReliable) return DecodeStatus::BadKind;", new="    r.ReadBits(4);"),
    # ---- the reliable channel
    dict(id="u10", name="an ack that does not advance counts as progress", file=RC, old="    if (ack <= m_sendBase) return;    // nothing new", new="    if (ack < m_sendBase) return;    // nothing new"),
    dict(id="u11", name="an ack of a message never sent is applied", file=RC, old="    if (ack > m_nextSeq) {\n        ++m_counters.ackBeyondSent;   // an ack of a message that was never sent: not the peer's to give, and not applied\n        return;\n    }\n", new=""),
    dict(id="u12", name="the early window is 33 wide", file=RC, old="} else if (seq - m_expected < kWindow) {", new="} else if (seq - m_expected <= kWindow) {"),
    dict(id="u13", name="a message with the expected number is a duplicate", file=RC, old="        if (seq < m_expected) {\n            ++m_counters.duplicates;", new="        if (seq <= m_expected) {\n            ++m_counters.duplicates;"),
    dict(id="u14", name="a packet with messages is never acked on its own", file=RC, old="    m_ackOwed = true;\n    auto deliver", new="    auto deliver"),
    dict(id="u15", name="the resend interval is exclusive", file=RC, old="sinceSend >= m_config.resendMicros", new="sinceSend > m_config.resendMicros"),
    dict(id="u16", name="the timeout is exclusive", file=RC, old="sinceProgress >= m_config.timeoutMicros", new="sinceProgress > m_config.timeoutMicros"),
    dict(id="u17", name="packets do not shrink after an unanswered repeat", file=RC, old="const size_t cap = std::max<size_t>(1, kWindow >> std::min<uint32_t>(m_streak, 5));", new="const size_t cap = kWindow;"),
    dict(id="u18", name="the send window is 33", file=RC, old="m_queue.size() >= kWindow) {\n        ++m_counters.sendRefused;", new="m_queue.size() > kWindow) {\n        ++m_counters.sendRefused;"),
    dict(id="u19", name="the timeout runs from the channel's making and not from the first unacknowledged send", file=RC, old="    if (m_queue.empty()) m_progressAt = m_time.NowMicros();\n", new=""),
    dict(id="u20", name="a datagram from another address is read", file=RC, old="    if (datagram.from != m_config.peer) {\n        ++m_counters.refusedSource;\n        return false;\n    }\n", new=""),
    dict(id="u21", name="the owner's queue is unbounded", file=RC, old="            if (m_ready.size() >= kMaxReady) {\n                ++m_counters.tooFarAhead;   // the owner has not read what it has: not taken, not acked, so the sender repeats it\n                continue;\n            }\n", new=""),
    dict(id="u22", name="a window that is answered does not go back to full", file=RC, old="    m_progressAt = m_time.NowMicros();\n    m_streak = 0;\n", new="    m_progressAt = m_time.NowMicros();\n"),
    dict(id="u23", name="an ack-only packet is sent every Pump while one is owed (never cleared)", file=RC, old="    ++m_counters.acksSent;\n    m_ackOwed = false;", new="    ++m_counters.acksSent;"),
    dict(id="u24", name="a dead channel still takes a datagram", file=RC, old="bool ReliableChannel::Accept(const Datagram& datagram) {\n    if (m_dead) return false;\n", new="bool ReliableChannel::Accept(const Datagram& datagram) {\n"),
    # ---- the demultiplexer
    dict(id="u30", name="the control channel's packets go to the game view", file=DM, old="else if (kind == 3) target = &m_control;", new="else if (kind == 3) target = &m_game;"),
    dict(id="u31", name="a sync packet (kind 2) is dropped", file=DM, old="if (kind == 1 || kind == 2) target = &m_game;", new="if (kind == 1) target = &m_game;"),
    dict(id="u32", name="a view's queue holds 257", file=DM, old="if (target->m_queue.size() >= kMaxQueued) {", new="if (target->m_queue.size() > kMaxQueued) {"),
    dict(id="u33", name="a read goes on after the wanted view has something", file=DM, old="read < kMaxPerCall && wanted.m_queue.empty(); ++read) {", new="read < kMaxPerCall && wanted.m_queue.size() < 100000; ++read) {"),
    dict(id="u34", name="a datagram of an unknown kind goes to the game view", file=DM, old="        if (target == nullptr) {\n            ++m_stats.droppedOtherKind;\n            continue;\n        }\n", new="        if (target == nullptr) target = &m_game;\n"),
    # ---- the handshake
    dict(id="u40", name="the first joiner is slot 0", file=HS, old="joiner.slot = static_cast<uint8_t>(1 + Joined());", new="joiner.slot = static_cast<uint8_t>(Joined());"),
    dict(id="u41", name="any world is welcome", file=HS, old="            if (m.worldHash != m_config.worldHash) {", new="            if (false) {"),
    dict(id="u42", name="the start is planned from time 0", file=HS, old="PlanStart(now, m_config.startTick, rtt, jitter, m_config.marginMicros)", new="PlanStart(0, m_config.startTick, rtt, jitter, m_config.marginMicros)"),
    dict(id="u43", name="the start is planned from the fastest joiner", file=HS, old="        rtt = std::max(rtt, j->rtt);", new="        rtt = std::min(rtt == 0 ? j->rtt : rtt, j->rtt);"),
    dict(id="u44", name="the host is Done without waiting for the acks", file=HS, old="        if (allAcked) m_state = HandshakeState::Done;", new="        if (allAcked || true) m_state = HandshakeState::Done;"),
    dict(id="u45", name="a joiner keeps the host's own table entry", file=HS, old="            m_result.peers[0] = m_host;   // the host's own entry is where it was dialed: it cannot know how a joiner reaches it\n", new=""),
    dict(id="u46", name="a joiner's own timeout is exclusive", file=HS, old="} else if (now >= m_beganAt && now - m_beganAt >= m_config.timeoutMicros) {\n        m_state = HandshakeState::Failed;\n        m_failure = \"no Start", new="} else if (now >= m_beganAt && now - m_beganAt > m_config.timeoutMicros) {\n        m_state = HandshakeState::Failed;\n        m_failure = \"no Start"),
    dict(id="u47", name="a Pong that is not for the ping that is out is taken", file=HS, old="!m_pingOutstanding || m.t0 != m_pingSentAt) return;", new="!m_pingOutstanding) return;"),
    dict(id="u48", name="a joiner reports its jitter as its round trip", file=HS, old="                report.rtt = m_clock.RttMicros();", new="                report.rtt = m_clock.JitterMicros();"),
    dict(id="u49", name="the joiner converts the host's instant with the wrong sign (uses RemoteFromLocal)", file=HS, old="m_result.startAtMicros = m_clock.LocalFromRemote(m.startAtHost);", new="m_result.startAtMicros = m_clock.RemoteFromLocal(m.startAtHost);"),
    dict(id="u50", name="the host refuses a stranger's first packet whose first number is not 0 no longer", file=HS, old=" || packet.messages.empty() || packet.firstSeq != 0) {", new=" || packet.messages.empty()) {"),
    dict(id="u51", name="a full game answers a stranger (a slot past the table)", file=HS, old="    if (m_startSent || active >= static_cast<size_t>(m_config.playerCount) - 1 || turnedAway >= kMaxRejected) {", new="    if (m_startSent || turnedAway >= kMaxRejected) {"),
    # ---- the UDP transport (real sockets)
    dict(id="u60", name="a datagram of exactly 1200 bytes is refused on the way out", file=UT, old="if (data == nullptr || size == 0 || size > kMaxDatagramBytes) {", new="if (data == nullptr || size == 0 || size >= kMaxDatagramBytes) {"),
    dict(id="u61", name="a datagram of exactly 1200 bytes is dropped on the way in", file=UT, old="        if (size == 0 || size > kMaxDatagramBytes) {\n            ++m_counters.droppedInvalid;", new="        if (size == 0 || size >= kMaxDatagramBytes) {\n            ++m_counters.droppedInvalid;"),
    dict(id="u62", name="a dropped invalid datagram is not counted", file=UT, old="        if (size == 0 || size > kMaxDatagramBytes) {\n            ++m_counters.droppedInvalid;\n            continue;", new="        if (size == 0 || size > kMaxDatagramBytes) {\n            continue;"),
    dict(id="u63", name="the socket stays blocking", file=UT, old="    if (!SetNonBlocking(h)) return fail(", new="    if (!SetNonBlocking(h) && false) return fail("),
    dict(id="u64", name="the socket binds every interface whatever it was asked", file=UT, old="    addr.sin_addr.s_addr = htonl(bindHost);\n    addr.sin_port = htons(port);\n    if (::bind", new="    addr.sin_addr.s_addr = htonl(0);\n    addr.sin_port = htons(port);\n    if (::bind"),
    dict(id="u65", name="bytes sent are not counted", file=UT, old="    ++m_counters.sent;\n    m_counters.bytesSent += size;", new="    ++m_counters.sent;"),
    dict(id="u66", name="the sender's port is read in network order", file=UT, old="out.from = Address{ntohl(from.sin_addr.s_addr), ntohs(from.sin_port)};", new="out.from = Address{ntohl(from.sin_addr.s_addr), from.sin_port};"),
    dict(id="u67", name="an empty send reaches the system", file=UT, old="if (data == nullptr || size == 0 || size > kMaxDatagramBytes) {", new="if (data == nullptr || size > kMaxDatagramBytes) {"),
    dict(id="u68", name="a failed bind is not an error", file=UT, old="if (::bind(h, reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)) != 0) return fail(", new="if (::bind(h, reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)) < -1) return fail("),
    dict(id="u69", name="the last send error is not kept", file=UT, old="        m_lastError = \"send: \" + Describe(SocketErrno());\n", new=""),
    # ---- the wall clock
    dict(id="u70", name="a stamp can be 0", file=WT, old="    return static_cast<uint64_t>(elapsed > 0 ? elapsed / 1000 : 0) + 1;", new="    return static_cast<uint64_t>(elapsed > 0 ? elapsed / 1000 : 0);"),
    dict(id="u71", name="the clock runs ten times fast", file=WT, old="elapsed / 1000 : 0) + 1;", new="elapsed / 100 : 0) + 1;"),
    dict(id="u72", name="a sleep of nothing is a sleep of a microsecond (harmless) and a sleep returns at once", file=WT, old="    std::this_thread::sleep_for(", new="    if (micros < 1000000000ull) return;\n    std::this_thread::sleep_for("),
    # ---- the proof's glue (test_netproof)
    dict(id="u80", name="the damage of the negative control is not applied", file=NP, old="        if (t == tick && slot < damaged.size() && !damaged[slot].empty()) damaged[slot][0] ^= 0x40;\n", new="", suites=PROOF),
    dict(id="u81", name="an axis is a payload over 32 and not 64", file=NP, old="static_cast<int8_t>(payloads[slot][0])) / 64.0f;", new="static_cast<int8_t>(payloads[slot][0])) / 32.0f;", suites=PROOF),
    dict(id="u82", name="the mover hashes the world before it moves it", file=NP, old="        const uint64_t hash = Supersonic::StateHash::Compute(registry);\n        m_trail->emplace_back(tick, hash);\n        if (m_onTick) m_onTick(tick, hash);", new="        m_trail->emplace_back(tick, 0);\n        if (m_onTick) m_onTick(tick, 0);", suites=PROOF),
    dict(id="u83", name="the glue does not top up after a pump", file=NP, old="        TopUpLocal(m_session, runTick);   // what the Pump's acks made room for\n", new="", suites=PROOF),
    dict(id="u84", name="the glue does not top up after a tick", file=NP, old="        TopUpLocal(m_session, registry.ctx().get<Supersonic::SimulationClock>().runTick);\n", new="        (void)registry;\n", suites=PROOF),
    dict(id="u85", name="the glue never flushes what the top-up pushed", file=NP, old="        m_session.Flush();                // and what that pushed goes out in this frame\n", new="", suites=PROOF),
    dict(id="u86", name="the bot presses the same byte for every player", file=NP, old="    uint64_t x = tick * 0x9E3779B97F4A7C15ull + (uint64_t(slot) + 1) * 0xBF58476D1CE4E5B9ull;", new="    uint64_t x = tick * 0x9E3779B97F4A7C15ull + (uint64_t(slot) * 0 + 1) * 0xBF58476D1CE4E5B9ull;", suites=PROOF),
    dict(id="u87", name="the trail's tick is the run tick and not the tick that ran", file=NP, old="runTick - 1;\n        for (unsigned slot", new="runTick;\n        for (unsigned slot", suites=PROOF),
]

# S26 round 3, review pass: the mutants of what the review's fixes changed or added

Wave 5, lane C, 22 December 2026, on `8df5fa2` (the review pass's fixes, with their tests). The harness is `mutate.py` (`S26_MUTANTS=mutants5`), the list is `mutants5.py`, each mutant is ONE textual change to ONE
file (or one edit pair) of a scratch worktree (`git worktree add --detach /tmp/w5-mut-s26`, a Release tree with the editor, the plugin and the headless program off), and `patches/v01.patch` to `patches/v34.patch` are the
mutants as `git diff`. Round 3's own 62 mutants and its sweep are `README-round3.md` and are not repeated.

**What the review pass changed, and so what is mutated:** the channel's held early message (`ReliableChannel.cpp`: one statement), the handshake host's beginning of a channel and its Start (`Handshake.cpp`: a
condition and a guard), the proof's check that its link was in the path (`test_netproof.cpp`), the two-process script and the program it runs (`verify-net-udp.sh`, `net_peer_host.cpp`: the oracle, the link lines, the
delay, the strict numbers, the scrubbed environment, a 77 in any pair, the self-probe), the socket cases (`test_netsock.cpp`: the loopback probe, the non-local bind, the descriptor case, and `UdpTransport.cpp`'s close of a
socket whose bind failed) and the no-socket scan (`test_netwire.cpp`). A mutant is killed by a suite (run from the worktree's root), or by a COMMAND run after them: the script, `test_netsock` in a network namespace
with the loopback down (`unshare -n`), or with it up and `net.ipv4.ip_nonlocal_bind=1` (`lo_up.py`), or the script over a stand-in that is NOT CHECKED for one pair (`standin77.sh`). Each such command was run first
against the unmutated tree and ended as expected (0, and 77 four times).

**Three gaps were found while the mutants were being planned, by asking of each which case would kill it, and were closed BEFORE the run (so their mutants are killed in it, and the table does not show the gap):**
(1) a window of 31 treated as full for the Start (`v06`) would have lived, because the one case held a window of exactly 32: the case is a helper run at 31 and at 32. (2) A `net_peer_host` that ignores
`SUPERSONIC_NET_DELAY` (`v19`) would have lived, because the delay a loopback measures is 2, the delay the plain pair asks for: the three-player pair is told 3 and every process must say it ran at the delay it was
told, with a judge function and three controls (`v26`). (3) `sendto` dropped from the socket tokens (`v30`) would have lived, because the case that planted every token iterated the list it tested, so a token
removed from the list took its own case with it: the list is spelled out a second time in the test. Two mutants (`v26`, `v30`) did not apply in the first run (their `old` text had moved, or occurred twice) and were
rewritten and run again (`EV/mut5b`); the tests were not changed between the two runs.

| Id | File | What it breaks | Caught by |
|---|---|---|---|
| v01 | `ReliableChannel.cpp` | the held copy behind the next expected number is not erased | killed: test_netsock, `testAHeldMessageWhoseNumberIsReachedWithTheOwnersQueueFullDoesNotBlockTheOnesAfterIt` |
| v02 | `ReliableChannel.cpp` | the drain of held messages ignores the owner's queue bound | killed: test_netsock, `testAHeldMessageWhoseNumberIsReachedWithTheOwnersQueueFullDoesNotBlockTheOnesAfterIt` |
| v03 | `ReliableChannel.cpp` | the erase takes the copy under the next expected number too | killed: test_netsock, `testMessagesThatArriveOutOfOrderAreHeldAndDeliveredInOrderOnce` |
| v04 | `ReliableChannel.cpp` | the erase takes the FUTURE copies and keeps the stale ones | killed: test_netsock, `testMessagesThatArriveOutOfOrderAreHeldAndDeliveredInOrderOnce` |
| v05 | `Handshake.cpp` | the host says Start into a joiner's full window | killed: test_netsock, `joinerThatReadsNothingFillsTheHostsWindow` |
| v06 | `Handshake.cpp` | a window of 31 is full for the Start (off by one the other way) | killed: test_netsock, `joinerThatReadsNothingFillsTheHostsWindow` |
| v07 | `Handshake.cpp` | a joiner that was turned away counts in the Start's window check | ALIVE, argued equivalent: a joiner that was turned away is sent one message, the Reject, so its window never holds more than one; the guard it skips cannot be true for it |
| v08 | `Handshake.cpp` | a channel begins with any message that reads as a handshake message | killed: test_netsock, `testAStrangerWhoseFirstMessageIsNotAHelloReservesNothing` |
| v09 | `Handshake.cpp` | a channel begins with a message that is not read at all (the default is a Hello) | killed: test_netsock, `testAStrangerWhoseFirstMessageIsNotAHelloReservesNothing` |
| v10 | `Handshake.cpp` | a stranger's first message that is not a Hello is not counted as ignored | killed: test_netsock, `testAFullGameAndAnotherProtocolAreNotAnsweredAndHarmNothing`, `testAPacketThatDoesNotBeginAtMessageZeroReservesNothing`, `testAStrangerWhoseFirstMessageIsNotAHelloReservesNothing` |
| v11 | `test_netproof.cpp` | every machine's demux reads the raw endpoint and not its LinkSimulator (s01) | killed: test_netproof, `checkTheLinkCarriedTheRunAndDamagedWhatThePresetDamages` |
| v12 | `test_netproof.cpp` | over real UDP the wire is the raw socket and not the simulator (s02) | killed: test_netproof, `checkTheLinkCarriedTheRunAndDamagedWhatThePresetDamages` |
| v13 | `test_netproof.cpp` | a preset that damages datagrams is not held to damage any | ALIVE, by construction: a deleted assertion is seen only with the defect it exists for. That defect is `v14` (a link that damages nothing), and `v14` is killed AT that assertion (`test_netproof.cpp:429`, 7 failures): with both applied the suite passes |
| v14 | `LinkSimulator.cpp` | a link that never loses, duplicates or reorders (Chance is false) | killed: test_netproof, `checkTheLinkCarriedTheRunAndDamagedWhatThePresetDamages` |
| v15 | `LockstepSession.cpp` | two processes swap players 0 and 1 at tick 60 in the session's compose (the shared defect the old script passed) | killed: test_netproof, `checkRun`; and the two-process script: `FAIL (plain) against the oracle: the first 300 hashes are not the lone host's (their digest is 9e7a949281110298, the oracle's is 9081c46be205e070); ` |
| v16 | `net_peer_host.cpp` | net_peer_host ignores SUPERSONIC_NET_LINK | killed: the two-process script: `FAIL (lossy) lossy-host.log: no '[NetPeer] the socket is behind a LinkSimulator, preset wifi' line: the link was not put in the path; lossy-join1.log:` |
| v17 | `net_peer_host.cpp` | net_peer_host reports no damage by its link | killed: the two-process script: `FAIL (lossy) the link damaged no datagram in the whole run (a link that does nothing is no link); ` |
| v18 | `net_peer_host.cpp` | net_peer_host takes a port over 65535 (it wraps to 0) | killed: the two-process script: `FAIL (usage) SUPERSONIC_NET_PORT=65536: exit 2, [NetPeer] handshake failed: only 0 of 1 joiners had joined and reported within 15000000 us (0 welcomed` |
| v19 | `net_peer_host.cpp` | net_peer_host does not read SUPERSONIC_NET_DELAY | killed: the two-process script: `FAIL (three) three-host.log did not run at the input delay of 3 it was told; three-join1.log did not run at the input delay of 3 it was told; three-jo` |
| v20 | `net_peer_host.cpp` | net_peer_host does not probe its own loopback | killed: the script in a namespace with the loopback down (it must end 77): `FAIL (plain) the first process exited 2, not 0` |
| v21 | `verify-net-udp.sh` | the script ends 0 after a pair that did not run | killed: the script over the stand-in that is NOT CHECKED for the lossy pair only (it must end 77): `NOT CHECKED (lossy) - [NetPeer] NOT CHECKED: no UDP socket on 127.0.0.1 here (stand-in). This is not a pass.` |
| v22 | `verify-net-udp.sh` | the oracle's judge accepts every trail | killed: the two-process script: `CONTROL BROKEN: the oracle's judge accepted a trail that is not the oracle's` |
| v23 | `verify-net-udp.sh` | the oracle's digest is not folded over all eight bytes of a hash | killed: the two-process script: `CONTROL BROKEN: the digest of 300 small hashes is not the independent value (got b474bd477585c13b)` |
| v24 | `verify-net-udp.sh` | a pair over a link need not have damaged anything | killed: the two-process script: `CONTROL BROKEN: a pair over wifi whose link damaged nothing was accepted` |
| v25 | `verify-net-udp.sh` | the processes inherit the caller's SUPERSONIC_NET_ variables | killed: the two-process script: `FAIL (scrub) a process of this script read a variable of the caller's environment: [NetPeer] SUPERSONIC_NET_PORT is a decimal number from 0 to 65535: ` |
| v26 | `verify-net-udp.sh` | the input-delay judge accepts any delay | killed: the two-process script: `CONTROL BROKEN: a process that ran at a delay of 3 was accepted for a delay of 2` |
| v27 | `UdpTransport.cpp` | an Open whose bind failed keeps its socket (the destructor closes nothing) | killed: test_netsock, `testAnOpenThatFailsLeavesNoSocketBehind` |
| v28 | `test_netsock.cpp` | the socket cases do not ask whether a datagram reaches the loopback | killed: test_netsock in a network namespace with the loopback down (it must end Skipped, 77): `  FAIL tests/test_netsock.cpp:270` |
| v29 | `test_netsock.cpp` | a bind of an address that is not the machine's that succeeds is a failure again | killed: test_netsock with the loopback up and net.ipv4.ip_nonlocal_bind=1 (it must end Skipped, 77): `  FAIL tests/test_netsock.cpp:398` |
| v30 | `test_netwire.cpp` | `sendto` is not a socket token | killed: test_netwire, `testTheWireCodeHasNoClockNoThreadAndNoSocket` |
| v31 | `test_netwire.cpp` | `<windows.h>` is anybody's | killed: test_netwire, `testTheWireCodeHasNoClockNoThreadAndNoSocket` |
| v32 | `test_netwire.cpp` | the transport's file may name no socket token but the word | killed: test_netwire, `testTheWireCodeHasNoClockNoThreadAndNoSocket` |
| v33 | `test_netwire.cpp` | the clock's file may name a socket token | killed: test_netwire, `testTheWireCodeHasNoClockNoThreadAndNoSocket` |
| v34 | `test_netwire.cpp` | a socket token in a comment is code | killed: test_netwire, `testTheWireCodeHasNoClockNoThreadAndNoSocket` |

34 mutants: 32 killed, 2 alive and argued (`v07` is equivalent; `v13` is a deleted assertion, which only its defect `v14` can show, and `v14` is killed at that assertion); none that does not build.

## The statement sweep of the changed regions

`sweep.py` (`S26_SWEEP_SUITES=test_netsock`) deleted one statement at a time from the regions the fixes touched: `ReliableChannel::AcceptPacket`'s receive branch, `HandshakeHost::route` and `HandshakeHost::maybeStart`
(63 statements): 45 killed, 15 do not build (a deleted declaration or a now-unused value is an error under `-Werror`), 3 alive.
- `Handshake.cpp:284` `m_result = HandshakeResult{};`: alive, and unobservable: it sets a member of `HandshakeResult` to the value its default initialiser already gives it (the same redundant initialisers the round 3 sweep argued).
- `Handshake.cpp:285` `m_result.slot = 0;`: alive, and unobservable: it sets a member of `HandshakeResult` to the value its default initialiser already gives it (the same redundant initialisers the round 3 sweep argued).
- `Handshake.cpp:294` `m_result.hostOffsetMicros = 0;`: alive, and unobservable: it sets a member of `HandshakeResult` to the value its default initialiser already gives it (the same redundant initialisers the round 3 sweep argued).

What the sweep did NOT cover, and why: `UdpTransport.cpp` was swept by round 3 (and its one new fact, the close on a failed bind, is `v27`); the script and `net_peer_host.cpp` are not pure functions of a hash, and their
statements are the mutants above; the handoff says what only the owner's machines can show (the Windows half of `UdpTransport.cpp`, a descriptor case that is compiled out there).

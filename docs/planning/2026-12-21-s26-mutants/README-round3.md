# S26 round 3: the mutants of the UDP transport, the wall clock, the reliable packet and channel, the demultiplexer, the handshake and the proof's glue

Wave 5, lane C, 22 December 2026. The harness is `mutate.py` (`S26_MUTANTS=mutants4`), the list is `mutants4.py`, each mutant is ONE textual change to ONE file of a scratch worktree (`git worktree add --detach /tmp/w5-mut-s26`,
a Release tree with the editor, the plugin and the headless program off) and `patches/u01.patch` to `patches/u87.patch` are the mutants as `git diff`. `make_readme_round3.py` writes this file from the run's results.

The first run was against the tests of `b6de9f6`; the mutants that did not build (a warning that is an error under `SUPERSONIC_WERROR`, so the first text had to be written so that it still builds) or that lived were run again after
the cases they asked for were added (`4758df1`). The statement sweep ran against the same tests (`4758df1`) and its alive statements again after the cases it asked for (`01490a5`, then `ce39abb` for the last four).

| Id | File | What it breaks | Caught by |
|---|---|---|---|
| u01 | `ReliablePacket.cpp` | a varint of exactly 128 is sized as one byte | killed: test_netsock, `testAReliablePacketIsTheseBytes` |
| u02 | `ReliablePacket.cpp` | the numbers of a packet may end ON 2^62 (one past what is held) | killed: test_netsock, `testWhatCannotBeSaidIsRefusedAndLeavesNothing` |
| u03 | `ReliablePacket.cpp` | an ack of 2^62 is encoded | killed: test_netsock, `testWhatCannotBeSaidIsRefusedAndLeavesNothing` |
| u04 | `ReliablePacket.cpp` | a packet of 33 messages decodes | ALIVE in the first run: a case was added; killed: test_netsock, `testWhatIsNotTheOneEncodingIsMalformedAndTheThreeKindsAreToldApart` |
| u05 | `ReliablePacket.cpp` | a message length over 1024 is allocated and read | killed: test_netsock (crashed: what():  std::bad_alloc) |
| u06 | `ReliablePacket.cpp` | bytes left after the packet are not refused | killed: test_netsock, `testABodyAloneIsRefusedOrReadAsOneEncodingOfAnotherPacket` |
| u07 | `ReliablePacket.cpp` | the seal ignores the protocol id on the way in | did not build in the first run (a warning that is an error): rewritten; killed: test_netsock, `testAReliablePacketIsTheseBytes` |
| u08 | `ReliablePacket.cpp` | a first number with no messages is encoded | killed: test_netsock, `testWhatCannotBeSaidIsRefusedAndLeavesNothing` |
| u09 | `ReliablePacket.cpp` | the decoder does not check the kind | killed: test_netsock, `testABodyAloneIsRefusedOrReadAsOneEncodingOfAnotherPacket` |
| u10 | `ReliableChannel.cpp` | an ack that does not advance counts as progress | killed: test_netsock, `testAnAckThatDoesNotAdvanceDoesNotRestartTheTimeoutAndAnIdleChannelGetsItsFullTimeoutFromTheFirstSend` |
| u11 | `ReliableChannel.cpp` | an ack of a message never sent is applied | killed: test_netsock (crashed: free(): double free detected in tcache 2) |
| u12 | `ReliableChannel.cpp` | the early window is 33 wide | killed: test_netsock, `testMessagesThatArriveOutOfOrderAreHeldAndDeliveredInOrderOnce` |
| u13 | `ReliableChannel.cpp` | a message with the expected number is a duplicate | killed: test_netsock, `testMessagesCrossACleanLinkOnceAndInOrderAndAreAcked` |
| u14 | `ReliableChannel.cpp` | a packet with messages is never acked on its own | killed: test_netsock, `testMessagesCrossACleanLinkOnceAndInOrderAndAreAcked` |
| u15 | `ReliableChannel.cpp` | the resend interval is exclusive | ALIVE in the first run: a case was added; killed: test_netsock, `testAnUnansweredMessageIsRepeatedEveryInterval` |
| u16 | `ReliableChannel.cpp` | the timeout is exclusive | killed: test_netsock, `testAChannelWithNoProgressIsDeadAfterExactlyItsTimeoutAndStaysDead` |
| u17 | `ReliableChannel.cpp` | packets do not shrink after an unanswered repeat | killed: test_netsock, `testEveryPresetDeliversEveryMessageOnceAndInOrderBothWays` |
| u18 | `ReliableChannel.cpp` | the send window is 33 | killed: test_netsock, `testTheWindowIsThirtyTwoAndAMessageIsAtMostAKilobyte` |
| u19 | `ReliableChannel.cpp` | the timeout runs from the channel's making and not from the first unacknowledged send | killed: test_netsock, `testAnAckThatDoesNotAdvanceDoesNotRestartTheTimeoutAndAnIdleChannelGetsItsFullTimeoutFromTheFirstSend` |
| u20 | `ReliableChannel.cpp` | a datagram from another address is read | killed: test_netsock, `testAPacketFromAnotherAddressOrOfAnotherGameOrOfNothingIsRefusedAndCounted` |
| u21 | `ReliableChannel.cpp` | the owner's queue is unbounded | killed: test_netsock, `testAChannelThatTheOwnerDoesNotReadStopsTakingMessagesAndTheSenderRepeatsThem` |
| u22 | `ReliableChannel.cpp` | a window that is answered does not go back to full | ALIVE in the first run: a case was added; killed: test_netsock, `testAWindowThatIsUnansweredShrinksAndAnAnsweredOneGoesBackToFull` |
| u23 | `ReliableChannel.cpp` | an ack-only packet is sent every Pump while one is owed (never cleared) | killed: test_netsock, `testMessagesCrossACleanLinkOnceAndInOrderAndAreAcked` |
| u24 | `ReliableChannel.cpp` | a dead channel still takes a datagram | killed: test_netsock, `testAChannelWithNoProgressIsDeadAfterExactlyItsTimeoutAndStaysDead` |
| u30 | `TransportDemux.cpp` | the control channel's packets go to the game view | killed: test_netsock, `testTheDemuxHandsEachKindToItsViewAndDropsTheRest` |
| u31 | `TransportDemux.cpp` | a sync packet (kind 2) is dropped | killed: test_netsock, `testTheDemuxHandsEachKindToItsViewAndDropsTheRest` |
| u32 | `TransportDemux.cpp` | a view's queue holds 257 | killed: test_netsock, `testAViewsQueueIsBoundedAndAFloodOfOneKindDoesNotStarveTheOther` |
| u33 | `TransportDemux.cpp` | a read goes on after the wanted view has something | did not build in the first run (a warning that is an error): rewritten; killed: test_netsock, `testTheDemuxHandsEachKindToItsViewAndDropsTheRest` |
| u34 | `TransportDemux.cpp` | a datagram of an unknown kind goes to the game view | killed: test_netsock, `testTheDemuxHandsEachKindToItsViewAndDropsTheRest` |
| u40 | `Handshake.cpp` | the first joiner is slot 0 | killed: test_netsock, `testTwoPlayersAgreeOnSlotsTheTableTheTickAndTheInstantOnEveryPreset` |
| u41 | `Handshake.cpp` | any world is welcome | killed: test_netsock, `testAWorldThatDiffersIsRejectedTakesNoSlotAndLeavesTheHostRunning` |
| u42 | `Handshake.cpp` | the start is planned from time 0 | killed: test_netsock, `testTwoPlayersAgreeOnSlotsTheTableTheTickAndTheInstantOnEveryPreset` |
| u43 | `Handshake.cpp` | the start is planned from the fastest joiner | ALIVE in the first run: a case was added; killed: test_netsock, `testThreePlayersAreSlottedInTheOrderTheirHellosArriveAndShareOneTable` |
| u44 | `Handshake.cpp` | the host is Done without waiting for the acks | did not build in the first run (a warning that is an error): rewritten; killed: test_netsock, `testAJoinerThatGoesSilentEndsTheHostsHandshakeInFailureWithASentence` |
| u45 | `Handshake.cpp` | a joiner keeps the host's own table entry | killed: test_netsock, `testAHostBoundToEveryInterfaceIsTheAddressTheJoinerDialedInTheTable` |
| u46 | `Handshake.cpp` | a joiner's own timeout is exclusive | ALIVE in the first run: a case was added; killed: test_netsock, `testAWelcomedJoinerThatNeverGetsStartEndsAtItsOwnTimeout` |
| u47 | `Handshake.cpp` | a Pong that is not for the ping that is out is taken | ALIVE in the first run: a case was added; killed: test_netsock, `testAPongThatIsNotForThePingThatIsOutIsIgnored` |
| u48 | `Handshake.cpp` | a joiner reports its jitter as its round trip | killed: test_netsock, `testThreePlayersAreSlottedInTheOrderTheirHellosArriveAndShareOneTable` |
| u49 | `Handshake.cpp` | the joiner converts the host's instant with the wrong sign (uses RemoteFromLocal) | killed: test_netsock, `testTwoPlayersAgreeOnSlotsTheTableTheTickAndTheInstantOnEveryPreset` |
| u50 | `Handshake.cpp` | the host refuses a stranger's first packet whose first number is not 0 no longer | ALIVE in the first run: a case was added; killed: test_netsock, `testAPacketThatDoesNotBeginAtMessageZeroReservesNothing` |
| u51 | `Handshake.cpp` | a full game answers a stranger (a slot past the table) | ALIVE in the first run: a case was added; killed: test_netsock, `testAJoinerThatArrivesWhenTheGameIsFullButNotStartedIsNotAnswered` |
| u60 | `UdpTransport.cpp` | a datagram of exactly 1200 bytes is refused on the way out | killed: test_netsock, `testADatagramCrossesTheSocketAsItLeftAndTheReceiverKnowsWhoSentIt` |
| u61 | `UdpTransport.cpp` | a datagram of exactly 1200 bytes is dropped on the way in | killed: test_netsock, `testADatagramCrossesTheSocketAsItLeftAndTheReceiverKnowsWhoSentIt` |
| u62 | `UdpTransport.cpp` | a dropped invalid datagram is not counted | killed: test_netsock, `testAnEmptyOrOversizeDatagramThatArrivesIsDroppedAndCountedAndTheNextIsStillRead` |
| u63 | `UdpTransport.cpp` | the socket stays blocking | did not build in the first run (a warning that is an error): rewritten; killed: test_netsock (crashed: ) |
| u64 | `UdpTransport.cpp` | the socket binds every interface whatever it was asked | killed: test_netsock, `testASocketOnPortZeroSaysWhichPortItGotAndIsLoopback` |
| u65 | `UdpTransport.cpp` | bytes sent are not counted | killed: test_netsock, `testADatagramCrossesTheSocketAsItLeftAndTheReceiverKnowsWhoSentIt` |
| u66 | `UdpTransport.cpp` | the sender's port is read in network order | killed: test_netsock, `testADatagramCrossesTheSocketAsItLeftAndTheReceiverKnowsWhoSentIt` |
| u67 | `UdpTransport.cpp` | an empty send reaches the system | killed: test_netsock, `testWhatCannotBeSentIsRefusedAndWhatIsSentIsCounted` |
| u68 | `UdpTransport.cpp` | a failed bind is not an error | killed: test_netsock, `testAPortInUseAndAnAddressThatIsNotThisMachinesAreRefusedWithASentence` |
| u69 | `UdpTransport.cpp` | the last send error is not kept | ALIVE in the first run: a case was added; killed: test_netsock, `testASendTheSystemFailsIsCountedAndItsSentenceKept` |
| u70 | `WallTime.cpp` | a stamp can be 0 | killed: test_netsock, `testTheWallClockIsMonotonicStartsAboveZeroAndSleepsAtLeastWhatItWasAsked` |
| u71 | `WallTime.cpp` | the clock runs ten times fast | killed: test_netsock, `testTheWallClockRunsAtTheRateOfTheSystemsOwnClock` |
| u72 | `WallTime.cpp` | a sleep of nothing is a sleep of a microsecond (harmless) and a sleep returns at once | killed: test_netsock, `testTheWallClockIsMonotonicStartsAboveZeroAndSleepsAtLeastWhatItWasAsked` |
| u80 | `NetPeer.hpp` | the damage of the negative control is not applied | killed: test_netproof, `testTheNegativeControlADamagedInputIsCaughtAtItsTickAndNoOtherByEveryPeersHash` |
| u81 | `NetPeer.hpp` | an axis is a payload over 32 and not 64 | killed: test_netproof, `testWhatTheLoneHostRunsIsPinnedAndAPerfectLinkRunsIt` |
| u82 | `NetPeer.hpp` | the mover hashes the world before it moves it | killed: test_netproof, `testTheNegativeControlADamagedInputIsCaughtAtItsTickAndNoOtherByEveryPeersHash` |
| u83 | `NetPeer.hpp` | the glue does not top up after a pump | killed: test_netproof, `testARunWhoseAcksAreSlowRefusesALocalPushAndTakesItAgainAndNeverDeadlocks` (through `checkRun`: "a perfect link with acks ten seconds apart: every peer ran 700 ticks within the limit") |
| u84 | `NetPeer.hpp` | the glue does not top up after a tick | ALIVE, argued equivalent: the glue's per-frame top-up (after the Pump) pushes everything the per-tick top-up would, a tick later at most; what the peers compute is a function of the payloads of each tick, and every hash comparison is the same. It is a latency property (a frame of several ticks has its later pushes at the frame's end). |
| u85 | `NetPeer.hpp` | the glue never flushes what the top-up pushed | ALIVE, argued equivalent: a push that is not flushed goes out in the next Pump (the driver's top-of-frame pump, a few hundred microseconds later in the real run): a latency property, invisible to a hash of the world. |
| u86 | `NetPeer.hpp` | the bot presses the same byte for every player | did not build in the first run (a warning that is an error): rewritten; killed: test_netproof, `testWhatTheLoneHostRunsIsPinnedAndAPerfectLinkRunsIt` |
| u87 | `NetPeer.hpp` | the trail's tick is the run tick and not the tick that ran | killed: test_netproof, `checkRun`, in every case that calls it ("peer 0's trail begins at the agreed start tick 0": 32 failures) |

62 mutants: 60 killed, 2 alive and argued equivalent, 0 alive without an argument, 0 that do not build.

## The statement sweep of the new code

`sweep.py` deletes one statement at a time from a file (`S26_SWEEP_SUITES=test_netsock`), rebuilds and runs the suite: killed, alive, or does not build (a deleted declaration or a now-unused value is a compile error under `-Werror`). The first sweep read every statement of `ReliablePacket.cpp`, `ReliableChannel.cpp`, `Handshake.cpp`, `TransportDemux.cpp` and the second half of `UdpTransport.cpp` (504 statements); 83 statements were alive at first; the alive ones got the cases named in `01490a5` and `ce39abb` and were swept again (a later sweep replaces an earlier verdict for the same statement). The three passes' verdicts are `sweep-round3.jsonl` (each line tagged with its `pass`), and `python3 sweep_tally.py` re-derives the counts of this section from it (504 statements, 83 alive after the first pass, 38 after the last; the per-file table below).

| File | killed | alive | does not build |
|---|---|---|---|
| `Handshake.cpp` | 175 | 15 | 79 |
| `ReliableChannel.cpp` | 62 | 5 | 25 |
| `ReliablePacket.cpp` | 38 | 0 | 20 |
| `TransportDemux.cpp` | 17 | 0 | 8 |
| `UdpTransport.cpp` | 20 | 18 | 22 |

### What is still alive, and why it may be

| File | Line | Statement | Why |
|---|---|---|---|
| `Handshake.cpp` | 67 | `break;` | the last case of a switch: the break is the end of it |
| `Handshake.cpp` | 69 | `if (w.Failed()) return false;` | unreachable: a handshake message is under 100 bytes and the writer's cap is 255 |
| `Handshake.cpp` | 76 | `if (data == nullptr // size == 0 // size > kMaxMessageBytes) return false;` | redundant: BitReader treats a null buffer as empty, and a message over 255 bytes cannot be one encoding (bytes are left over) |
| `Handshake.cpp` | 123 | `break;` | the last case of a switch |
| `Handshake.cpp` | 241 | `break;` | the last case of a switch |
| `Handshake.cpp` | 276 | `m_result = HandshakeResult{};` | redundant with the member's own initialiser |
| `Handshake.cpp` | 277 | `m_result.slot = 0;` | redundant: the slot's default is 0 |
| `Handshake.cpp` | 286 | `m_result.hostOffsetMicros = 0;` | redundant: the offset's default is 0 |
| `Handshake.cpp` | 306 | `if (m_state != HandshakeState::Running) return;` | a state that is not Running has nothing left to decide: the checks after it only move a Running handshake |
| `Handshake.cpp` | 312 | `return;` | the loop ends with the state Failed either way |
| `Handshake.cpp` | 364 | `m_pingOutstanding = false;` | redundant: a repeat of the Pong is also refused by `m_reported` and by the t0 that no longer matches the ping that is out |
| `Handshake.cpp` | 406 | `break;` | the end of a case |
| `Handshake.cpp` | 414 | `if (m_state == HandshakeState::Failed) return;` | a Failed joiner that is stepped again sends only acknowledgments and decides nothing |
| `Handshake.cpp` | 420 | `hello.type = HandshakeType::Hello;` | redundant: a message's default type is Hello |
| `Handshake.cpp` | 429 | `if (m_state != HandshakeState::Running) return;` | a state that is not Running has nothing left to decide |
| `ReliableChannel.cpp` | 106 | `sentCount = 0;` | redundant: both callers initialise `count` to 0 before the call |
| `ReliableChannel.cpp` | 107 | `if (first < m_sendBase // first >= m_nextSeq) return false;` | a guard no caller can trip: `Pump` calls `sendFrom` only with `m_sentUpTo < m_nextSeq` (and not below the base: `onAck` keeps it up) or with the base of a non-empty queue |
| `ReliableChannel.cpp` | 142 | `if (m_dead) return;` | the timeout check that follows sets nothing new for a dead channel and returns: the same observable behaviour |
| `ReliableChannel.cpp` | 157 | `sent = true;` | redundant for a resend interval above 0: the unsent loop has just set the last send to now, so the resend branch is not due, and the ack was cleared the line before |
| `ReliableChannel.cpp` | 168 | `sent = true;` | redundant for a resend interval above 0 for the same reason |
| `UdpTransport.cpp` | 93 | `if (m_ok) ::WSACleanup();` | inside `#if defined(_WIN32)`: not compiled here (L9) |
| `UdpTransport.cpp` | 103 | `if (!transport->m_runtime.Ok()) return fail(transport->m_runtime.Error());` | `SocketRuntime` cannot fail where there is nothing to start (every platform but Windows) |
| `UdpTransport.cpp` | 106 | `if (h == kInvalid) return fail("no UDP socket: " + Describe(SocketErrno()));` | `socket()` fails only without permission or descriptors, which no case can make this box do; the `bind` failures beside it (an address in use, an address that is not this machine's) are held |
| `UdpTransport.cpp` | 114 | `BOOL off = FALSE;` | inside `#if defined(_WIN32)`: not compiled here (L9) |
| `UdpTransport.cpp` | 115 | `DWORD returned = 0;` | inside `#if defined(_WIN32)`: not compiled here (L9) |
| `UdpTransport.cpp` | 116 | `constexpr DWORD kSioUdpConnReset = IOC_IN / IOC_VENDOR / 12;` | inside `#if defined(_WIN32)`: not compiled here (L9) |
| `UdpTransport.cpp` | 117 | `::WSAIoctl(h, kSioUdpConnReset, &off, sizeof(off), nullptr, 0, &returned, nullptr, nullptr` | inside `#if defined(_WIN32)`: not compiled here (L9) |
| `UdpTransport.cpp` | 139 | `++m_counters.errors;` | a closed transport: the transport is closed only by its destructor, so no call can reach it |
| `UdpTransport.cpp` | 140 | `return true;   // a closed transport loses the datagram as a path does` | the same |
| `UdpTransport.cpp` | 143 | `addr.sin_family = AF_INET;` | Linux accepts an address family of 0 on a UDP `sendto`; Windows does not (L9) |
| `UdpTransport.cpp` | 144 | `addr.sin_addr.s_addr = htonl(to.host);` | every send in the suite is to 127.0.0.1 and an address of 0.0.0.0 reaches this machine too: the destination HOST is held by L11 (two machines) |
| `UdpTransport.cpp` | 160 | `if (m_socket < 0) return false;` | a closed transport (see 139) |
| `UdpTransport.cpp` | 166 | `int fromLength = sizeof(from);` | inside `#if defined(_WIN32)`: not compiled here (L9) |
| `UdpTransport.cpp` | 176 | `++m_counters.droppedInvalid;` | the Windows-only branch of a datagram larger than the buffer (`WSAEMSGSIZE`): POSIX truncates silently and the buffer is one byte over the limit |
| `UdpTransport.cpp` | 177 | `continue;` | the same |
| `UdpTransport.cpp` | 179 | `++m_counters.errors;` | an operating-system error that is not 'nothing there' or a reset, which no test can make the system produce |
| `UdpTransport.cpp` | 180 | `m_lastError = "receive: " + Describe(e);` | the same |
| `UdpTransport.cpp` | 181 | `return false;` | the same |

The `UdpTransport.cpp` statements under `#if defined(_WIN32)` (WSACleanup, WSAIoctl and the Windows error mapping) are not compiled on this box, so no sweep of them is possible here: they are L9's.

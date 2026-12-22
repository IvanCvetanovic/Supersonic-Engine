# S26 round 2 (steps 3 and 4): the mutation pass and the statement sweep

Wave 5, lane C, 22 December 2026, on the commits `9b418f3` (step 3, `LinkSimulator`) and `9b9e31c` (step 4, `NetClock`, `SyncPacket`, `LockstepSession`). Round 1's pass is `README.md`, in this folder; this is round 2's and is
kept apart because `make_readme.py` regenerates that file whole. Every mutant is ONE textual change to ONE file of a scratch worktree (`git worktree add --detach /tmp/w5-mut-s26`, a Release tree with the editor, the plugin
and the headless program off), built and run against `test_netlink` (and, for the four `e` mutants, `test_netwire`), with the same limits as round 1 (4 GiB of address space, 60 s of CPU, a bounded output file).
`patches/<id>.patch` is each mutant as `git diff`. The harness is `mutate.py` and `sweep.py` (they read `S26_MUTANTS=mutants2`, `S26_SWEEP_SUITES` and `S26_MUT_OUT`), the list is `mutants2.py` and this file is written by `make_readme2.py`.
**A mutant a suite cannot kill is a finding, and the answer is a test or a written reason: never a mutant dropped.**

## The first run, and what it left alive

83 mutants (`a01` to `d40`) on the tests of `9b9e31c`: **72 killed, 11 alive**. The eleven that lived, and what was done about each (the tests are `46d0d59`'s: eight were killed by the re-run and three are argued equivalent; `b11` is the one new mutant the re-run added):

| Id | What it breaks | What was done | Now |
|---|---|---|---|
| a04 | a chance of N parts per million is N + 1 | test added: a leg of `testBelowAndChanceAreIntegerArithmetic`: for four seeds, the first draw's residue is a chance that is false and the residue plus one a chance that is true | killed: test_netlink, `testBelowAndChanceAreIntegerArithmetic` |
| b04 | slot 16 is encodable | equivalent: a slot of 16 does not fit the four bits `WriteBits` is asked for, so the writer fails and the encoder answers false either way. The two guards are each redundant beside the other and needed together: `b11` deletes both and is killed. | ALIVE (argued equivalent) |
| b09 | the decoder does not clear what it was handed on a refusal | test added: `testASyncPacketHasOneEncodingAndEveryDamageIsRefused` hands every refused decode a packet that is NOT empty and requires it empty afterwards, and a null and a too-long buffer likewise | killed: test_netlink, `testASyncPacketHasOneEncodingAndEveryDamageIsRefused` |
| c08 | the suggested delay may be 0 | equivalent: the delay is `ceil((rtt / 2 + jitter + tick) / tick)`, which is at least 1 for any tick above 0 (the frame margin is itself a whole tick), and a tick of 0 answers the most before the clamp is reached, so the clamp's lower bound of 1 is never what decides. | ALIVE (argued equivalent) |
| c13 | a packet sent before it was received by the peer is believed | equivalent: with `t2 < t1` the held time `t2 - t1` wraps to a number near 2^64, which is more than any round trip (under 2^60) and is refused by the very next test, `held > trip`, and counted as refused by the same counter. | ALIVE (argued equivalent) |
| d05 | a packet that names the local slot is taken | test added: `testWhatIsNotFromThePlayerItNamesIsRefusedBeforeItTouchesATick` has a second table in which the session's own endpoint sends an input packet and a sync packet that name the local slot | killed: test_netlink, `testWhatIsNotFromThePlayerItNamesIsRefusedBeforeItTouchesATick` |
| d14 | a tick the sink refused is skipped, not retried | test added: `testATickTheSinkRefusesHoldsTheSessionAtThatTickAndIsCountedEveryTime`: a refused tick holds the session at that tick, is offered again at every pump and nothing later is offered | killed: test_netlink, `testATickTheSinkRefusesHoldsTheSessionAtThatTickAndIsCountedEveryTime` |
| d15 | a refused compose is not counted | test added: the same case: every refusal is counted, not the first only | killed: test_netlink, `testATickTheSinkRefusesHoldsTheSessionAtThatTickAndIsCountedEveryTime` |
| d23 | an older sync's echo replaces a newer one | test added: `testTheEchoIsTheNewestSyncAnOlderOneArrivingLaterChangesNothing` | killed: test_netlink, `testTheEchoIsTheNewestSyncAnOlderOneArrivingLaterChangesNothing` |
| d24 | one echo is sampled again every time it is repeated | test added: `testOneEchoIsOneSampleHoweverOftenItIsRepeated` | killed: test_netlink, `testOneEchoIsOneSampleHoweverOftenItIsRepeated` |
| d33 | a pump takes one datagram too many | test added: `testAPumpTakesAtMostFiveHundredAndTwelveDatagramsWhateverIsWaiting` (a transport that always has one more datagram) | killed: test_netlink, `testAPumpTakesAtMostFiveHundredAndTwelveDatagramsWhateverIsWaiting` |

`b11` is not one of the 83: deleting the slot's range check AND the writer's failure check together (each is redundant beside the other, `b04`) is killed by `testASyncPacketCannotBeMadeOfWhatItCannotSay`'s slot-16 leg, which shows the two guards are not both dead.

## The mutants (88)

85 killed by a suite, 3 alive and argued equivalent (above), 0 did not build. `a` is the link and its generator, `b` the sync packet's codec, `c` the clock, `d` the lockstep session, `e` the no-clock scan.
A row's "Caught by" is the first assertion that failed, resolved to its case in the file the run saw: `9b9e31c`'s for a mutant that was not re-run, `46d0d59`'s (the final tests) for the twelve that were and for `e01` to `e04`.

| Id | File | What it breaks | Caught by |
|---|---|---|---|
| a01 | `LinkSimulator.cpp` | SplitMix64's increment is one off | test_netlink, `testTheGeneratorIsSplitMix64` |
| a02 | `LinkSimulator.cpp` | the first mixer shift is 29 | test_netlink, `testTheGeneratorIsSplitMix64` |
| a03 | `LinkSimulator.cpp` | the last mixer shift is 30 | test_netlink, `testTheGeneratorIsSplitMix64` |
| a04 | `LinkSimulator.cpp` | a chance of N parts per million is N + 1 | test_netlink, `testBelowAndChanceAreIntegerArithmetic` |
| a05 | `LinkSimulator.cpp` | a jitter of at most J is at most J + 1 | test_netlink, `testADefaultProfileIsAPerfectLinkAndTheCountersSayWhatHappened` |
| a06 | `LinkSimulator.cpp` | the duplicate's jitter is the original's (one draw fewer in use) | test_netlink, `testDuplicatesAreCopiesWithTheirOwnJitter` |
| a07 | `LinkSimulator.cpp` | the reorder draw is taken before the jitter draw | test_netlink, `testEachPresetsDeliveredStreamIsPinned` |
| a08 | `LinkSimulator.cpp` | a datagram of exactly the MTU is dropped | test_netlink, `testTheMtuDropsWhatIsTooBigAndSendStillSaysTrue` |
| a09 | `LinkSimulator.cpp` | the burst loss applies outside a burst | test_netlink, `testADefaultProfileIsAPerfectLinkAndTheCountersSayWhatHappened` |
| a10 | `LinkSimulator.cpp` | the queue's limit is inclusive | test_netlink, `testTheBandwidthCapSpacesDatagramsAndDropsATail` |
| a11 | `LinkSimulator.cpp` | a datagram occupies the link for its size rounded down | test_netlink, `testEachPresetsDeliveredStreamIsPinned` |
| a12 | `LinkSimulator.cpp` | the link is free again as soon as a datagram is sent (no queue builds) | test_netlink, `testTheBandwidthCapSpacesDatagramsAndDropsATail` |
| a13 | `LinkSimulator.cpp` | a held datagram is released a microsecond late | test_netlink, `testADefaultProfileIsAPerfectLinkAndTheCountersSayWhatHappened` |
| a14 | `LinkSimulator.cpp` | the send number is not kept (equal release times are released in key order of address and bytes) | test_netlink (exit -6, no assertion line) |
| a15 | `LinkSimulator.cpp` | the copy of a duplicated datagram is not made | test_netlink, `testDuplicatesAreCopiesWithTheirOwnJitter` |
| a16 | `LinkSimulator.cpp` | a reordered datagram is not counted | test_netlink, `testReorderingDelaysTheChosenAndLetsTheRestOvertake` |
| a17 | `LinkSimulator.cpp` | the chain never leaves a burst | test_netlink, `testBurstLossComesInRunsAndUniformLossDoesNot` |
| b01 | `SyncPacket.cpp` | a flag the format does not define is accepted | test_netlink, `testASyncPacketHasOneEncodingAndEveryDamageIsRefused` |
| b02 | `SyncPacket.cpp` | a byte after the body is accepted | test_netlink, `testASyncPacketHasOneEncodingAndEveryDamageIsRefused` |
| b03 | `SyncPacket.cpp` | the echo's numbers are written without the flag | test_netlink, `testASyncPacketCannotBeMadeOfWhatItCannotSay` |
| b04 | `SyncPacket.cpp` | slot 16 is encodable | ALIVE: equivalent: a slot of 16 does not fit the four bits `WriteBits` is asked for, so the writer fails and the encoder answers false either way. The two guards are each redundant beside the other and needed together: `b11` deletes both and is killed. |
| b05 | `SyncPacket.cpp` | the echo's two times are written in the other order | test_netlink, `testASyncPacketIsTheseBytes` |
| b06 | `SyncPacket.cpp` | the seal ignores the protocol id | test_netlink, `testASyncPacketIsTheseBytes` |
| b07 | `SyncPacket.cpp` | another kind reads as Malformed, not BadKind | test_netlink, `testASyncPacketHasOneEncodingAndEveryDamageIsRefused` |
| b08 | `SyncPacket.cpp` | the ack and the clock are written in the other order | test_netlink, `testASyncPacketIsTheseBytes` |
| b09 | `SyncPacket.cpp` | the decoder does not clear what it was handed on a refusal | test_netlink, `testASyncPacketHasOneEncodingAndEveryDamageIsRefused` |
| b10 | `SyncPacket.cpp` | the encoder leaves a stale buffer when it refuses | test_netlink, `testASyncPacketCannotBeMadeOfWhatItCannotSay` |
| b11 | `SyncPacket.cpp` | the slot's range check AND the writer's failure check are both gone (each is redundant beside the other: b04 and the sweep show it) | test_netlink, `testASyncPacketCannotBeMadeOfWhatItCannotSay` |
| c01 | `NetClock.cpp` | the offset is halved by a shift (rounds toward minus infinity, not zero) | test_netlink, `testAFourTimeSampleGivesTheRoundTripAndTheOffset` |
| c02 | `NetClock.cpp` | the time the peer held the packet is not taken off the round trip | test_netlink, `testAFourTimeSampleGivesTheRoundTripAndTheOffset` |
| c03 | `NetClock.cpp` | a peer that held a packet longer than the trip took is believed | test_netlink, `testSamplesThatCannotBeTrueAreRefusedAndKeepNothing` |
| c04 | `NetClock.cpp` | of equal round trips the OLDEST is chosen | test_netlink, `testTheEstimateIsTheSampleWithTheLeastRoundTrip` |
| c05 | `NetClock.cpp` | the jitter is the largest round trip, not the spread | test_netlink, `testTheEstimateIsTheSampleWithTheLeastRoundTrip` |
| c06 | `NetClock.cpp` | a shifted time is not clamped at the top | test_netlink, `testLocalAndRemoteTimeAreInverseAndClamped` |
| c07 | `NetClock.cpp` | the local time of a remote one moves the wrong way | test_netlink, `testLocalAndRemoteTimeAreInverseAndClamped` |
| c08 | `NetClock.cpp` | the suggested delay may be 0 | ALIVE: equivalent: the delay is `ceil((rtt / 2 + jitter + tick) / tick)`, which is at least 1 for any tick above 0 (the frame margin is itself a whole tick), and a tick of 0 answers the most before the clamp is reached, so the clamp's lower bound of 1 is never what decides. |
| c09 | `NetClock.cpp` | the suggested delay rounds down | test_netlink, `testSuggestedInputDelayAndPlannedStart` |
| c10 | `NetClock.cpp` | the suggested delay has no frame's margin | test_netlink, `testSuggestedInputDelayAndPlannedStart` |
| c11 | `NetClock.cpp` | the planned start waits a whole round trip, not half | test_netlink, `testSuggestedInputDelayAndPlannedStart` |
| c12 | `NetClock.cpp` | the window never fills (one sample is all it keeps) | test_netlink, `testAFourTimeSampleGivesTheRoundTripAndTheOffset` |
| c13 | `NetClock.cpp` | a packet sent before it was received by the peer is believed | ALIVE: equivalent: with `t2 < t1` the held time `t2 - t1` wraps to a number near 2^64, which is more than any round trip (under 2^60) and is refused by the very next test, `held > trip`, and counted as refused by the same counter. |
| c14 | `NetClock.cpp` | a time past the clock's range is believed | test_netlink, `testSamplesThatCannotBeTrueAreRefusedAndKeepNothing` |
| c15 | `NetClock.cpp` | a refused sample is not counted | test_netlink, `testSamplesThatCannotBeTrueAreRefusedAndKeepNothing` |
| c16 | `NetClock.cpp` | a clock with no estimate shifts times by a stale offset after Reset | test_netlink, `testTheEstimateIsTheSampleWithTheLeastRoundTrip` |
| d01 | `LockstepSession.cpp` | a tick is complete without the last player's input | test_netlink, `testTheStartIsNeutralTicksForTheDelayAndTheFirstPumpSaysSo` |
| d02 | `LockstepSession.cpp` | every player's slot is composed with the local bytes | test_netlink, `testATickIsComposedOnlyWhenEveryPlayerHasItAndWithTheirOwnBytes` |
| d03 | `LockstepSession.cpp` | a differing repeat of a tick replaces the first copy | test_netlink, `testTheFirstCopyOfATickWinsAndADifferingRepeatIsCountedNotApplied` |
| d04 | `LockstepSession.cpp` | a packet is taken from whatever address it came from | test_netlink, `testWhatIsNotFromThePlayerItNamesIsRefusedBeforeItTouchesATick` |
| d05 | `LockstepSession.cpp` | a packet that names the local slot is taken | test_netlink, `testWhatIsNotFromThePlayerItNamesIsRefusedBeforeItTouchesATick` |
| d06 | `LockstepSession.cpp` | an ack can move backward | test_netlink, `testAnAckIsTheFirstTickNotHeldAndOnlyEverMovesForward` |
| d07 | `LockstepSession.cpp` | an ack past the newest scheduled tick is believed | test_netlink, `testAnAckIsTheFirstTickNotHeldAndOnlyEverMovesForward` |
| d08 | `LockstepSession.cpp` | the window past the floor is one tick too wide | test_netlink, `testTicksBeforeTheStartBehindTheRunAndPastTheWindowAreIgnoredAndCounted` |
| d09 | `LockstepSession.cpp` | the tick at the floor is stale | test_netlink, `testATickIsComposedOnlyWhenEveryPlayerHasItAndWithTheirOwnBytes` |
| d10 | `LockstepSession.cpp` | a tick before the start is stored | test_netlink, `testTicksBeforeTheStartBehindTheRunAndPastTheWindowAreIgnoredAndCounted` |
| d11 | `LockstepSession.cpp` | the ack never moves over a tick that arrived out of order | test_netlink, `testTicksAreComposedInOrderWhateverOrderTheyArriveIn` |
| d12 | `LockstepSession.cpp` | the local stream is trimmed by the floor alone, whatever the peers acked | test_netlink (exit -6, no assertion line) |
| d13 | `LockstepSession.cpp` | the local stream may be one tick longer than the ring | test_netlink, `testLocalInputIsHeldUntilEveryoneHasItAndAFullStreamIsRefused` |
| d14 | `LockstepSession.cpp` | a tick the sink refused is skipped, not retried | test_netlink, `testATickTheSinkRefusesHoldsTheSessionAtThatTickAndIsCountedEveryTime` |
| d15 | `LockstepSession.cpp` | a refused compose is not counted | test_netlink, `testATickTheSinkRefusesHoldsTheSessionAtThatTickAndIsCountedEveryTime` |
| d16 | `LockstepSession.cpp` | the newest window is one tick short | test_netlink, `testRedundancyRepeatsTheNewestTheOldestGapAndStopsWhenAcked` |
| d17 | `LockstepSession.cpp` | the oldest-gap window is never sent | test_netlink, `testRedundancyRepeatsTheNewestTheOldestGapAndStopsWhenAcked` |
| d18 | `LockstepSession.cpp` | the oldest-gap window is sent on every pump | test_netlink, `testRedundancyRepeatsTheNewestTheOldestGapAndStopsWhenAcked` |
| d19 | `LockstepSession.cpp` | a new local tick does not send the newest window by itself | test_netlink, `testTheStartIsNeutralTicksForTheDelayAndTheFirstPumpSaysSo` |
| d20 | `LockstepSession.cpp` | the resend interval is never reached | test_netlink, `testRedundancyRepeatsTheNewestTheOldestGapAndStopsWhenAcked` |
| d21 | `LockstepSession.cpp` | a sync packet is not sent when the sync interval has passed | test_netlink, `testClocksAreEstimatedOverALinkWhoseOffsetIsKnown` |
| d22 | `LockstepSession.cpp` | an advanced ack is not told to the peer before the sync interval | test_netlink, `testAnAckThatDidNotArriveIsAskedForAgainWhenTheSenderRepeatsItself` |
| d23 | `LockstepSession.cpp` | an older sync's echo replaces a newer one | test_netlink, `testTheEchoIsTheNewestSyncAnOlderOneArrivingLaterChangesNothing` |
| d24 | `LockstepSession.cpp` | one echo is sampled again every time it is repeated | test_netlink, `testOneEchoIsOneSampleHoweverOftenItIsRepeated` |
| d25 | `LockstepSession.cpp` | the sample's third time is the peer's receive time | test_netlink, `testClocksAreEstimatedOverALinkWhoseOffsetIsKnown` |
| d26 | `LockstepSession.cpp` | a run waiting for the tick BEHIND the floor is reported | test_netlink, `testATickIsComposedOnlyWhenEveryPlayerHasItAndWithTheirOwnBytes` |
| d27 | `LockstepSession.cpp` | the missing players are the ones that have it | test_netlink, `testATickIsComposedOnlyWhenEveryPlayerHasItAndWithTheirOwnBytes` |
| d28 | `LockstepSession.cpp` | a peer is silent one microsecond late | test_netlink, `testASilentPeerIsReportedAndNeverReplacedByAnInput` |
| d29 | `LockstepSession.cpp` | the run of the start is one neutral tick too long | test_netlink, `testTheStartIsNeutralTicksForTheDelayAndTheFirstPumpSaysSo` |
| d30 | `LockstepSession.cpp` | a closed stall's time is not added to the total | test_netlink, `testAStallIsReportedWithWhoIsMissingAndForHowLong` |
| d31 | `LockstepSession.cpp` | the longest stall in frames is not kept | test_netlink, `testAStallIsReportedWithWhoIsMissingAndForHowLong` |
| d32 | `LockstepSession.cpp` | a stall's start is not counted as an episode | test_netlink, `testAStallIsReportedWithWhoIsMissingAndForHowLong` |
| d33 | `LockstepSession.cpp` | a pump takes one datagram too many | test_netlink, `testAPumpTakesAtMostFiveHundredAndTwelveDatagramsWhateverIsWaiting` |
| d34 | `LockstepSession.cpp` | a datagram that is neither kind is not counted as refused | test_netlink, `testWhatIsNotFromThePlayerItNamesIsRefusedBeforeItTouchesATick` |
| d35 | `LockstepSession.cpp` | the sync packet is never read | test_netlink, `testWhatIsNotFromThePlayerItNamesIsRefusedBeforeItTouchesATick` |
| d36 | `LockstepSession.cpp` | a repeat of what was composed is not noted for the ack | test_netlink, `testTheSimulationNeverAdvancesWithoutEveryPlayersInputOnEveryPreset` |
| d37 | `LockstepSession.cpp` | the ack owed for a repeat is owed again after it was sent | test_netlink, `testAnAckThatDidNotArriveIsAskedForAgainWhenTheSenderRepeatsItself` |
| d38 | `LockstepSession.cpp` | a silent peer is counted as heard whatever source it came from | test_netlink, `testASilentPeerIsReportedAndNeverReplacedByAnInput` |
| d39 | `LockstepSession.cpp` | a configuration with extra peers is valid | test_netlink, `testASessionWithAnImpossibleConfigurationIsInertAndSaysWhy` |
| d40 | `LockstepSession.cpp` | the start tick past 2^62 is valid | test_netlink, `testASessionWithAnImpossibleConfigurationIsInertAndSaysWhy` |
| e01 | `LockstepSession.cpp` | a clock in the session (the no-clock scan must see it) | test_netwire, `testTheWireCodeHasNoClockNoThreadAndNoSocket` |
| e02 | `NetClock.cpp` | a thread in the clock (the scan must see it) | test_netwire, `testTheWireCodeHasNoClockNoThreadAndNoSocket` |
| e03 | `LinkSimulator.cpp` | a clock in the link simulator (the scan must see it) | test_netwire, `testTheWireCodeHasNoClockNoThreadAndNoSocket` |
| e04 | `SyncPacket.cpp` | a socket header in the sync packet's codec (the scan must see it) | test_netwire, `testTheWireCodeHasNoClockNoThreadAndNoSocket` |

## The statement sweep

One statement (one line ending in `;`) deleted at a time from the four files of round 2's pure functions, whose bits a pinned stream, a packet or a composed tick depend on: all of `LinkSimulator.cpp` (the generator, the pipeline, the presets),
`SyncPacket.cpp`, `NetClock.cpp` and `LockstepSession.cpp`, on the sources of `9b9e31c` and the tests of that commit for the first pass, then the tests of `46d0d59` for the 32 that lived.

418 statements: **320 killed by a suite, 86 do not build** (a deleted declaration, a deleted `return` of a function that returns a value: the compiler refuses them), **12 alive** after the second pass, each argued below. The first pass left 32 alive.

| File | Statements | Killed | Do not build | Alive |
|---|---|---|---|---|
| `LinkSimulator.cpp` | 120 | 102 | 18 | 0 |
| `SyncPacket.cpp` | 48 | 39 | 7 | 2 |
| `NetClock.cpp` | 53 | 33 | 18 | 2 |
| `LockstepSession.cpp` | 197 | 146 | 43 | 8 |

The 32 the first pass left alive (the line numbers are those of `9b9e31c`):

| Statement | File and line | What was done | Now |
|---|---|---|---|
| `p.mtuBytes = 576;` | `LinkSimulator.cpp:99` | test added: the hostile preset's MTU is 576 and every other's 0 (`testPresetsAreNamedAndPerfectIsTheDefault`) | killed |
| `m_view.droppedFull = m_inner.Counters().droppedFull;` | `LinkSimulator.cpp:122` | test added: a full inbox is counted at the receiver and read through the simulator that wraps it (`testTheReceivePathIsTheInnerTransportsAndTheNoRouteCountIsToo`) | killed |
| `Pump();` | `LinkSimulator.cpp:218` | test added: a datagram that is due leaves when its sender's simulator is asked to Receive (same case) | killed |
| `break;` | `LockstepSession.cpp:44` | equivalent: the loop that follows ends on the same condition and the message is the same | alive (argued) |
| `if (!m_problem.empty()) return;` | `LockstepSession.cpp:49` | test added: an inert session's Flush, Complete and NeedsLocal touch no ring (there is none) and a delay of four billion ticks is refused, not built (`testASessionWithAnImpossibleConfigurationIsInertAndSaysWhy`) | killed |
| `peer.lastHeard = now;` | `LockstepSession.cpp:67` | test added: silence is counted from the session's own start and not from the clock's origin (`testASilentPeerIsReportedAndNeverReplacedByAnInput`) | killed |
| `peer.lastAckSent = c.startTick;` | `LockstepSession.cpp:68` | equivalent: the first sync is sent whatever the ack, and it writes the ack it sent over this value before anything reads it (the behaviour is held anyway: `testASessionThatStartsLateAsksForNoAckBeforeSomethingAdvances`) | alive (argued) |
| `if (!Valid()) return false;` | `LockstepSession.cpp:88` | test added: an inert session is never complete (same case as 49) | killed |
| `if (tick - m_floor >= kRingTicks) return false;` | `LockstepSession.cpp:90` | equivalent: no slot holds a tick 256 or more past the floor (a peer's tick that far ahead is refused as ahead, and the local stream is shorter than the ring and starts at or below the floor) | alive (argued) |
| `if (!Valid()) return;` | `LockstepSession.cpp:118` | test added: an inert session's pump takes nothing and sends nothing (same case) | killed |
| `trimLocal();` | `LockstepSession.cpp:212` | equivalent: the pump trims the local stream at the end of `compose`, and a sync packet is only handled inside a pump | alive (argued) |
| `trimLocal();` | `LockstepSession.cpp:263` | test added: `testTheStreamIsTrimmedWhenTheRunCatchesUpToAnAckAlreadyHeld` | killed |
| `if (last == 0) break;` | `LockstepSession.cpp:281` | unreachable: the oldest-gap window is cut from its newest end only while more than one tick is left, and one tick always fits a datagram (`testAWindowTooBigForADatagramIsCutAndTheRestStillGoesOut` sends the largest payload) | alive (argued) |
| `--last;` | `LockstepSession.cpp:282` | test added: `testTheOldestGapIsCutFromItsNewEndToFitAndTheSendsAreCounted` | killed |
| `bytes.clear();` | `LockstepSession.cpp:285` | unreachable: the callers never hand over an empty range (the newest window holds at least the newest tick, the gap at least the tick the peer needs), and a range of one fits | alive (argued) |
| `return false;` | `LockstepSession.cpp:286` | unreachable (same) | alive (argued) |
| `peer.lastInputSent = now;` | `LockstepSession.cpp:336` | test added: the resend interval counts from the last send, from a clock that is not at its origin (`testRedundancyRepeatsTheNewestTheOldestGapAndStopsWhenAcked`) | killed |
| `++m_counters.inputPacketsSent;` | `LockstepSession.cpp:344` | test added: both packets of a send are counted (same case, and `testTheOldestGapIsCutFromItsNewEndToFitAndTheSendsAreCounted`) | killed |
| `peer.lastGapSent = now;` | `LockstepSession.cpp:346` | test added: the gap is repeated at the resend interval and not before (the second case) | killed |
| `r.frames = 0;` | `LockstepSession.cpp:372` | equivalent: the not-stalled branch of the same function zeroes the frame count, so an episode starts from 0 either way | alive (argued) |
| `r.longestMicros = std::max(r.longestMicros, r.micros);` | `LockstepSession.cpp:379` | test added: the longest stall includes the one that is going on (`testAStallIsReportedWithWhoIsMissingAndForHowLong`) | killed |
| `if (m_count < 2) return 0;` | `NetClock.cpp:75` | equivalent: the ring is zero at construction and after Reset, and with one sample the loop's lowest and highest are the same number, so the spread is 0 either way | alive (argued) |
| `if (m_count == 0) return local;` | `NetClock.cpp:86` | test added: without an estimate the two clocks are the identity, past the clock's range too (`testLocalAndRemoteTimeAreInverseAndClamped`) | killed |
| `if (m_count == 0) return remote;` | `NetClock.cpp:91` | test added: the same case, the other direction | killed |
| `m_ring = {};` | `NetClock.cpp:98` | equivalent: a place at or past the sample count is never read, so the old samples left in it change nothing (the index, line 99, is what Reset must restart) | alive (argued) |
| `m_next = 0;` | `NetClock.cpp:99` | test added: a window that restarted where the last one stopped read the jitter from the wrong places (`testTheEstimateIsTheSampleWithTheLeastRoundTrip`, after Reset) | killed |
| `if (packet.slot >= kMaxSlots) return false;` | `SyncPacket.cpp:23` | equivalent beside line 37 (the writer's own failure), and the two are held together by `b11` | alive (argued) |
| `if (w.Failed()) return false;` | `SyncPacket.cpp:37` | equivalent beside line 23 (see there) | alive (argued) |
| `out = SyncPacket{};` | `SyncPacket.cpp:43` | test added: `testASyncBodyIsDecodedOrRefusedOnItsOwn` (a refused body leaves nothing of the earlier packet) | killed |
| `if (size > kMaxBodyBytes) return DecodeStatus::TooLong;` | `SyncPacket.cpp:44` | test added: the same case (a body too long for a datagram) | killed |
| `if (size < kMinBodyBytes) return DecodeStatus::TooShort;` | `SyncPacket.cpp:45` | test added: the same case (a body too short) | killed |
| `if (data == nullptr) return DecodeStatus::TooShort;` | `SyncPacket.cpp:46` | test added: the same case (a null buffer that claims bytes) | killed |

Everything else was killed by a suite or does not build: the full list, with each statement's first and final verdict, is `sweep-round2.jsonl` in this folder, and `sweep.py` reproduces it.

## What this does not hold

- The mutants were run with GCC 13.3 in Release, against `test_netlink` alone (and `test_netwire` for the `e` series): the wire of kind 1 is untouched by round 2 and is round 1's. A mutant that is undefined behaviour might be silent under another compiler; the suite's own bounds cases are what hold that.
- The first run's 71 kills that were not re-run were run against `9b9e31c`'s tests. `46d0d59` only ADDS cases and checks (three statements of an old case were changed to pre-fill a buffer: `git diff 9b9e31c 46d0d59 -- tests/test_netlink.cpp`), so a kill there is a kill now; the table says which file each line is resolved against.
- Nothing here runs a socket, a handshake or a second process: round 3's. The session is held by a `VirtualTime` and the loopback network, and the pacer by `testTheSimulationNeverAdvancesWithoutEveryPlayersInputOnEveryPreset` on the real `TickPacer`.
- The sweep deletes statements; it does not reorder or duplicate them. The mutants carry the orderings (`a07`, `a14`, `d08`, `d09`, `d10`).

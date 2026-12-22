# S26 round 1: the mutation pass and the statement sweep (and the review pass after it)

Round 2 (steps 3 and 4: the link simulator, the clock, the sync packet and the lockstep session) is in [README-round2.md](README-round2.md): 88 mutants and a 418-statement sweep.

Wave 5, lane C, 21 December 2026, on the tip of `wave5/c` after `41652fc` (the guard) with the tests of the closing commit. Every mutant below is ONE textual change to ONE file of a scratch worktree
(`git worktree add --detach /tmp/w5-mut-s26`, a Release tree with the editor off), built, and run against the three suites that can see the file: `test_netwire` for `core/net`, `test_replay` and `test_simdriver`
for the provider, the session and the host's bindings rule. The suite runs from the repository root with its address space capped (4 GiB), its CPU time capped (60 s) and its output written to a file with a size limit,
because a mutant that loops hands a suite an endless stream (the first sweep's one deleted `m_inbox.erase(first)` did exactly that, and filled the box's memory through the harness's own pipe).

`patches/<id>.patch` is each mutant as `git diff`; apply it to a clean checkout of the commit, build, run, and revert (`git checkout -- <file>`). The harness is in this folder (`mutate.py`, `mutants.py`, `sweep.py`,
`make_readme.py`): it needs the worktree path in `WT` and a built tree in `WT/build`. **A mutant a suite cannot kill is a finding, and the answer is a test or a written reason: never a mutant dropped.**

## The review pass of round 1 (same day, `w01` to `w24`)

Two reviewers found real defects in round 1 and the fix pass changed code: `HotReloadEngine::unload()` (it unregisters the plugin's scripts only for a module that engine opened), the `SimulationHost` constructor (a peer loads no plugin of its own when scripts are registered), `QueuedInputProvider` (bounded by a WINDOW that follows the run, not by a count), `RecordingSession::SetUp` (refuses to record or replay over a provider that was handed in), and the two decoders (a null buffer that claims bytes is `TooShort`). Every one of those statements is mutated here, on a scratch worktree of the commit that carries the fixes and their tests (`w01` to `w24`), and the mutants of the provider and the session (`p11` to `p22`, `s01` to `s06`) were run again on the new code: `p12` to `p15` and `p19` were written for the count-bounded queue and are rewritten for the window (their patches are the new ones).

The first run of the w-series left TWO findings and one equivalent, and they were answered before the final run:

- `w02` (the window's start could move back: `m_floor = floor` for the max) was ALIVE. A run never asks for an earlier tick, but the class does not rely on it. One check was added to the queue's follow-the-run block: an ask for tick 2 after tick 7 was handed reopens nothing. Now killed by test_replay.
- `w17` (only the host that sets the bindings up loads the plugin: the `PluginScriptCount() == 0` half of the constructor's condition removed) was killed by the constructor's SOURCE TEXT alone, and by nothing that runs. A leg was added to the plugin's ownership case: with the loader gone and a peer alive, a host built next loads the plugin again and runs the solo world. Now killed by the leg as well.
- `w24` (the datagram decoder reads the body before it checks the seal, so a version this build does not know that is sealed another way reads BadVersion and not BadChecksum) was written for the one check the card's own review asked for: the README and the case's name said a version and a kind are named "before anything else", which is not the order (size, then seal, then version, then kind). It was run BY HAND, the mutated object linked ahead of the suite's own archive, outside a worktree, and is killed by the 248 single-bit flips that already pinned the order and by the new check.
- `p20` (the floor overflows at the last tick) is now equivalent, with its reason in the table: it was killed in the first pass by a case that has since been rewritten, and the window's own first statement makes the saturation redundant.

`w12` is killed by a segmentation fault (a null buffer read, with no assertion line before it): that is the defect the finding named, shown by the crash it caused, and the kill is a poor message. `w20` plants a `<chrono>` include in `TickInputProvider.cpp` and is killed by the no-clock scan that now reads that file.

## The mutants (113)

109 killed by a suite, 4 alive (each argued equivalent below), 0 did not build.

| Id | File | What it breaks | Caught by |
|---|---|---|---|
| p01 | `TickInputProvider.cpp` | FeedTick drops the viewport | test_replay, `testASessionCarriesTheClicksAndTheViewportOfATick` |
| p02 | `TickInputProvider.cpp` | FeedTick drops the devices' actions and axes | test_replay, `testARecordingSessionStepsAndStopsWhereTheAppDid` |
| p03 | `TickInputProvider.cpp` | FeedTick drops the clicks | test_replay, `testASessionCarriesTheClicksAndTheViewportOfATick` |
| p04 | `TickInputProvider.cpp` | FeedTick drops the widgets' values | test_replay, `testASessionCarriesTheWidgetValuesOfATickAndAReplayIgnoresTheMouse` |
| p05 | `TickInputProvider.cpp` | FeedTick feeds the clicks before the devices | test_simdriver, `testATickIsFedInOnePlaceAndTheSessionAsksItsProviderOnceAfterTheHashHalf` |
| p06 | `TickInputProvider.cpp` | the recording provider keeps no clicks | test_replay, `testASessionCarriesTheClicksAndTheViewportOfATick` |
| p07 | `TickInputProvider.cpp` | the recording provider keeps no widget values | test_replay, `testASessionCarriesTheWidgetValuesOfATickAndAReplayIgnoresTheMouse` |
| p08 | `TickInputProvider.cpp` | the recording provider writes nothing down | test_replay (killed by a crash, signal 11, in the mutated world, with no assertion line before it: a kill, and a poor message) |
| p09 | `TickInputProvider.cpp` | the replaying provider has no guard past the file's end (answers true and feeds nothing) | test_replay, `testTheReplayingProviderFeedsTheTickTheFileHoldsAndNoOther` |
| p10 | `TickInputProvider.cpp` | the replaying provider feeds the previous tick | test_replay, `testARecordingSessionStepsAndStopsWhereTheAppDid` |
| p11 | `TickInputProvider.cpp` | the queue refuses a tick AT the floor (the next one to run) | test_replay, `testAQueuedTickIsFedAsAReplayedOneIs` |
| p12 | `TickInputProvider.cpp` | the queue accepts a tick below the floor (a tick that has run): its own test removed, the window's wrap-around is what refuses it | test_replay, `testTheQueueIsFirstWinsAndBoundedAndNeverTakesATickThatHasRun` |
| p13 | `TickInputProvider.cpp` | the queue is last-wins (a repeated tick is not refused) | test_replay, `testTheQueueIsFirstWinsAndBoundedAndNeverTakesATickThatHasRun` |
| p14 | `TickInputProvider.cpp` | the queue's window is one tick too wide | test_replay, `testTheQueueIsFirstWinsAndBoundedAndNeverTakesATickThatHasRun` |
| p15 | `TickInputProvider.cpp` | the queue has no bound (no window) | test_replay, `testTheQueueIsFirstWinsAndBoundedAndNeverTakesATickThatHasRun` |
| p16 | `TickInputProvider.cpp` | a refused push is not counted | test_replay, `testTheQueueIsFirstWinsAndBoundedAndNeverTakesATickThatHasRun` |
| p17 | `TickInputProvider.cpp` | a missing tick is not counted | test_replay, `testAMissingQueuedTickIsRefusedAndTheWorldDoesNotAdvance` |
| p18 | `TickInputProvider.cpp` | a handed tick is not counted | test_replay, `testAQueuedTickIsFedAsAReplayedOneIs` |
| p19 | `TickInputProvider.cpp` | the floor does not advance past a handed tick | test_replay, `testAQueuedTickIsFedAsAReplayedOneIs` |
| p20 | `TickInputProvider.cpp` | the floor overflows at the last tick | ALIVE, equivalent since the review pass: the first statement of `BeginTick` (`AdvanceFloor(runTick)`) has already taken the window's start to `UINT64_MAX`, and `max` keeps it there when `runTick + 1` wraps to 0; the saturating form is kept for a reader and for an edit that reorders the two |
| p21 | `TickInputProvider.cpp` | the queue keeps what is below the floor | test_replay, `testAQueuedTickIsFedAsAReplayedOneIs` |
| p22 | `TickInputProvider.cpp` | the queue hands a missing tick as if it were there (answers true) | test_replay, `testAMissingQueuedTickIsRefusedAndTheWorldDoesNotAdvance` |
| w01 | `TickInputProvider.cpp` | the window does not follow the run on a miss (a provider put in mid-run is stuck behind it) | test_replay, `testTheQueueIsFirstWinsAndBoundedAndNeverTakesATickThatHasRun` |
| w02 | `TickInputProvider.cpp` | the window's start can move back (no max) | test_replay, `testTheQueueTakesTheTickTheRunWaitsForWhateverElseIsQueued` |
| w03 | `TickInputProvider.cpp` | the queue is bounded by a count again (the wedge the review found) | test_replay, `testTheQueueTakesTheTickTheRunWaitsForWhateverElseIsQueued` |
| w04 | `TickInputProvider.cpp` | a window of nothing: only the tick the run is at is taken | test_replay, `testAQueuedTickIsFedAsAReplayedOneIs` |
| w05 | `TickInputProvider.cpp` | a tick the run has passed is kept (the window's start moves, what is below it stays) | test_replay, `testAQueuedTickIsFedAsAReplayedOneIs` |
| w06 | `TickInputProvider.cpp` | a miss does not count | test_replay, `testAMissingQueuedTickIsRefusedAndTheWorldDoesNotAdvance` |
| w07 | `RecordingSession.cpp` | a provider that was handed in is replaced by a later SetUp (the review's finding) | test_replay, `testAProviderCanOnlyBeInstalledOnAPlainSession` |
| w08 | `RecordingSession.cpp` | SetUp refuses a replay path only | test_replay, `testAProviderCanOnlyBeInstalledOnAPlainSession` |
| w09 | `RecordingSession.cpp` | SetUp refuses a record path only | test_replay, `testAProviderCanOnlyBeInstalledOnAPlainSession` |
| w10 | `RecordingSession.cpp` | SetUp refuses a session that asks for neither (a plain set-up is not a plain run any more) | test_replay, `testAProviderCanOnlyBeInstalledOnAPlainSession` |
| w11 | `RecordingSession.cpp` | SetInputProvider does not note the provider (the other order is not refused) | test_replay, `testAProviderCanOnlyBeInstalledOnAPlainSession` |
| w12 | `net/TickCommand.cpp` | the datagram decoder reads a null buffer | test_netwire (killed by a crash, signal 11, in the mutated world, with no assertion line before it: a kill, and a poor message) |
| w13 | `net/TickCommand.cpp` | the body decoder reads a null buffer | test_netwire, `testSizesAreBoundedBothWays` |
| w14 | `net/TickCommand.cpp` | a null buffer is answered Malformed and not TooShort | test_netwire, `testSizesAreBoundedBothWays` |
| w15 | `HotReloadEngine.cpp` | the engine unregisters the plugin's scripts although it opened no module (the review's first finding) | test_scripts, `testAnEngineThatOpenedNoModuleUnregistersNothingWhenItGoes` |
| w16 | `SimulationHost.cpp` | a peer reloads the plugin that is already registered (the second copy takes the scripts back when it goes) | test_simdriver, `testThePluginsScriptsBelongToTheProcessAndTheHostThatLoadedThemTakesThemAlongWithItBody` |
| w17 | `SimulationHost.cpp` | only the host that sets the bindings up loads the plugin | test_simdriver: the constructor's source text, and (since the review pass) the plugin's ownership case, whose last leg builds a host after the loader is gone: it finds no plugin script, loads nothing, and the case's `guardedCase` reports that the host threw for a script nobody registered |
| w18 | `SimulationHost.cpp` | a host loads the plugin only when it sets the bindings up or none are registered, and the count test is inverted | test_simdriver, `testThePluginsScriptsBelongToTheProcessAndTheHostThatLoadedThemTakesThemAlongWithItBody` |
| w19 | `SimulationDriver.cpp` | RunFrame stops feeding the snapshot of nothing held (a pressed key stands until a tick) | test_simdriver, `testRunFrameFeedsTheDevicesTheAwaySnapshot` |
| w20 | `TickInputProvider.cpp` | a clock in the input provider (the no-clock scan must see it) | test_netwire, `testTheWireCodeHasNoClockNoThreadAndNoSocket` |
| w21 | `TickInputProvider.cpp` | a pushed tick is accepted and not kept (the emplace deleted) | test_replay, `testAQueuedTickIsFedAsAReplayedOneIs` |
| w22 | `TickInputProvider.cpp` | a queued tick is handed and not fed (the FeedTick deleted) | test_replay, `testAQueuedTickIsFedAsAReplayedOneIs` |
| w23 | `RecordingSession.cpp` | SetUp logs that it was handed a provider and goes on (the return false deleted) | test_replay, `testAProviderCanOnlyBeInstalledOnAPlainSession` |
| w24 | `net/TickCommand.cpp` | the datagram decoder reads the body before the seal (a version this build does not know that is sealed another way reads BadVersion) | test_netwire, `testEveryFlippedBitOfADatagramIsRefused` |
| s01 | `RecordingSession.cpp` | the session never asks its provider | test_replay (killed by a crash, signal 11, in the mutated world, with no assertion line before it: a kill, and a poor message) |
| s02 | `RecordingSession.cpp` | a replaying session is handed a live provider | test_replay, `testARecordingSessionStepsAndStopsWhereTheAppDid` |
| s03 | `RecordingSession.cpp` | a recording session is handed a live provider | test_replay (killed by a crash, signal 11, in the mutated world, with no assertion line before it: a kill, and a poor message) |
| s04 | `RecordingSession.cpp` | SetInputProvider accepts a session that replays | test_replay, `testAProviderCanOnlyBeInstalledOnAPlainSession` |
| s05 | `RecordingSession.cpp` | SetInputProvider accepts a session that records | test_replay, `testAProviderCanOnlyBeInstalledOnAPlainSession` |
| s06 | `RecordingSession.cpp` | SetInputProvider accepts nothing (a null provider) | test_replay (killed by a crash, signal 11, in the mutated world, with no assertion line before it: a kill, and a poor message) |
| h01 | `SimulationHost.cpp` | ClaimBindings never refuses (any second host is accepted) | test_simdriver, `testASecondHostWithTheSameBindingsSharesThemAndOneWithOthersIsRefusedBody` |
| h02 | `SimulationHost.cpp` | ClaimBindings always refuses a second host (the old guard) | test_simdriver, `testTheSameWorldTwiceInOneProcessGivesTheSameHash` |
| h03 | `SimulationHost.cpp` | a second host sets the bindings up again | test_simdriver, `testASecondHostWithTheSameBindingsSharesThemAndOneWithOthersIsRefusedBody` |
| h04 | `SimulationHost.cpp` | the first host does not set the bindings up | test_simdriver, `testTheCtxContractOfAHeadlessHost` |
| h05 | `SimulationHost.cpp` | the claim is never dropped (a destroyed host keeps its bindings) | ALIVE, equivalent: the key is overwritten by the next first claim (`g_liveClaims == 0` takes the first-claimant branch), so clearing it when the last claim goes is hygiene that nothing reads |
| h06 | `SimulationHost.cpp` | the claim count is not decremented | test_simdriver, `testTheCtxContractOfAHeadlessHost` |
| h07 | `SimulationHost.cpp` | the key leaves out the input map | test_simdriver, `testASecondHostWithTheSameBindingsSharesThemAndOneWithOthersIsRefusedBody` |
| h08 | `SimulationHost.cpp` | the key leaves out the game flag | test_simdriver, `testASecondHostWithTheSameBindingsSharesThemAndOneWithOthersIsRefusedBody` |
| h09 | `SimulationHost.cpp` | the key leaves out the title | test_simdriver, `testASecondHostWithTheSameBindingsSharesThemAndOneWithOthersIsRefusedBody` |
| h10 | `SimulationHost.cpp` | a host that threw still holds a claim (the claim is made before the throw) | test_simdriver, `testASecondHostWithTheSameBindingsSharesThemAndOneWithOthersIsRefusedBody` |
| n01 | `net/BitStream.cpp` | WriteBits truncates a value that does not fit | test_netwire, `testAValueThatDoesNotFitIsAFailureAndNotATruncation` |
| n02 | `net/BitStream.cpp` | WriteBits has no cap check | test_netwire, `testTheCapIsAHardLimit` |
| n03 | `net/BitStream.cpp` | WriteBits accepts a width of 65 | test_netwire, `testAValueThatDoesNotFitIsAFailureAndNotATruncation` |
| n04 | `net/BitStream.cpp` | WriteVarUint drops the continuation flag | test_netwire, `testTheBitsAreWhereTheLayoutSaysTheyAre` |
| n05 | `net/BitStream.cpp` | the varint reader accepts a padded form (a last group of nothing) | test_netwire, `testVarUintIsTheShortestFormAndNothingElse` |
| n06 | `net/BitStream.cpp` | the varint reader accepts a tenth group above 1 | test_netwire, `testVarUintIsTheShortestFormAndNothingElse` |
| n07 | `net/BitStream.cpp` | the varint reader accepts a tenth group that goes on | test_netwire, `testAVarintThatNeverEndsAndAnInvertedRangeAreFailuresOfTheReader` |
| n08 | `net/BitStream.cpp` | zigzag spreads the wrong bit | test_netwire, `testZigzagKeepsTheSmallNumbersSmall` |
| n09 | `net/BitStream.cpp` | un-zigzag loses the sign | test_netwire, `testZigzagKeepsTheSmallNumbersSmall` |
| n10 | `net/BitStream.cpp` | WidthOf counts one bit too few | test_netwire, `testARangeIsTheFewestBitsThatHoldItsWidth` |
| n11 | `net/BitStream.cpp` | ReadRange accepts a code past the top | test_netwire, `testARangeIsTheFewestBitsThatHoldItsWidth` |
| n12 | `net/BitStream.cpp` | WriteRange accepts a value past the top | test_netwire, `testARangeIsTheFewestBitsThatHoldItsWidth` |
| n13 | `net/BitStream.cpp` | the reader accepts padding that is not zero | test_netwire, `testAlignmentAndWholeBytes` |
| n14 | `net/BitStream.cpp` | the reader reads past a short buffer's end (no bound) | test_netwire (killed by a crash, signal 11, in the mutated world, with no assertion line before it: a kill, and a poor message) |
| n15 | `net/BitStream.cpp` | FinishedCleanly ignores whole bytes left over | test_netwire, `testAMessageEndsWhereItSaidItDid` |
| n16 | `net/BitStream.cpp` | FinishedCleanly ignores non-zero bits left in the last byte | test_netwire, `testAMessageEndsWhereItSaidItDid` |
| n17 | `net/BitStream.cpp` | WriteBytes does not align first | test_netwire, `testAlignmentAndWholeBytes` |
| n18 | `net/BitStream.cpp` | ReadBytes does not align first | test_netwire, `testAlignmentAndWholeBytes` |
| n19 | `net/TickCommand.cpp` | the CRC ignores the protocol id | test_netwire, `testTheChecksumIsTheOneEverythingElseCallsCrc32` |
| n20 | `net/TickCommand.cpp` | the CRC polynomial has one bit wrong | test_netwire, `testTheChecksumIsTheOneEverythingElseCallsCrc32` |
| n21 | `net/TickCommand.cpp` | the CRC has no final inversion | test_netwire, `testTheChecksumIsTheOneEverythingElseCallsCrc32` |
| n22 | `net/TickCommand.cpp` | the seal is written big-endian | test_netwire, `testThePacketIsTheBytesTheWireFormatSays` |
| n23 | `net/TickCommand.cpp` | the seal is read big-endian | test_netwire, `testThePacketIsTheBytesTheWireFormatSays` |
| n24 | `net/TickCommand.cpp` | a packet's checksum is not checked | test_netwire, `testEveryFlippedBitOfADatagramIsRefused` |
| n25 | `net/TickCommand.cpp` | the decoder does not check the version | test_netwire, `testABodyAloneIsRefusedOrReadAsOneEncodingOfAnotherPacket` |
| n26 | `net/TickCommand.cpp` | the decoder does not check the kind | test_netwire, `testABodyAloneIsRefusedOrReadAsOneEncodingOfAnotherPacket` |
| n27 | `net/TickCommand.cpp` | the decoder checks the kind before the version | test_netwire, `testAVersionAndAKindThisBuildDoesNotKnowAreNamedBeforeAnythingElse` |
| n28 | `net/TickCommand.cpp` | the decoder accepts a newest tick older than its redundancy | test_netwire, `testABodyAloneIsRefusedOrReadAsOneEncodingOfAnotherPacket` |
| n29 | `net/TickCommand.cpp` | the decoder does not refuse a body left over | test_netwire, `testABodyAloneIsRefusedOrReadAsOneEncodingOfAnotherPacket` |
| n30 | `net/TickCommand.cpp` | the decoder does not refuse an oversized body | test_netwire, `testSizesAreBoundedBothWays` |
| n31 | `net/TickCommand.cpp` | the decoder does not refuse an oversized datagram | test_netwire (killed by a crash, signal 11, in the mutated world, with no assertion line before it: a kill, and a poor message) |
| n32 | `net/TickCommand.cpp` | the encoder has no payload cap | ALIVE, equivalent: `WriteBits(payload.size(), 8)` refuses a 256-byte payload by its own fit check one statement later, so the encoder answers false either way (the explicit check is the documented refusal) |
| n33 | `net/TickCommand.cpp` | the encoder accepts a slot past the table | ALIVE, equivalent: `WriteBits(slot, 4)` refuses a slot of 16 or more by its own fit check, so the encoder answers false either way |
| n34 | `net/TickCommand.cpp` | the encoder accepts a newest tick older than its redundancy | test_netwire, `testWhatCannotBeSaidIsRefusedAndLeavesNothing` |
| n35 | `net/TickCommand.cpp` | the encoder writes the payloads oldest first | test_netwire, `testThePacketIsTheBytesTheWireFormatSays` |
| n36 | `net/TickCommand.cpp` | the encoder writes the count, not count minus one | test_netwire, `testThePacketIsTheBytesTheWireFormatSays` |
| l01 | `net/LoopbackTransport.cpp` | an arrival wraps past the end of time | test_netwire, `testTimeNeverWrapsAndNeitherDoesAnArrival` |
| l02 | `net/LoopbackTransport.cpp` | a datagram arrives a microsecond early | test_netwire, `testADatagramArrivesWhenItsTimeHasComeAndNotBefore` |
| l03 | `net/LoopbackTransport.cpp` | a datagram arrives a microsecond late | test_netwire, `testADatagramArrivesWhenItsTimeHasComeAndNotBefore` |
| l04 | `net/LoopbackTransport.cpp` | a full inbox is counted at the sender | test_netwire, `testAnInboxThatIsFullDropsAndCountsAndTheRestIsKept` |
| l05 | `net/LoopbackTransport.cpp` | a full inbox does not drop | test_netwire, `testAnInboxThatIsFullDropsAndCountsAndTheRestIsKept` |
| l06 | `net/LoopbackTransport.cpp` | the send number is not kept (two arrivals at one time collide) | test_netwire, `testDatagramsComeOutByArrivalThenByTheOrderTheyWereSent` |
| l07 | `net/LoopbackTransport.cpp` | the last endpoint's port is not reachable | test_netwire, `testADatagramArrivesWhenItsTimeHasComeAndNotBefore` |
| l08 | `net/LoopbackTransport.cpp` | port 0 routes to the first endpoint | test_netwire, `testWhatIsTooBigOrNothingIsRefusedAndWhatIsLostIsNotAnError` |
| l09 | `net/LoopbackTransport.cpp` | an address on another host is routed | test_netwire, `testWhatIsTooBigOrNothingIsRefusedAndWhatIsLostIsNotAnError` |
| l10 | `net/LoopbackTransport.cpp` | an empty datagram is sent | test_netwire, `testWhatIsTooBigOrNothingIsRefusedAndWhatIsLostIsNotAnError` |
| l11 | `net/LoopbackTransport.cpp` | an oversized datagram is sent | test_netwire, `testWhatIsTooBigOrNothingIsRefusedAndWhatIsLostIsNotAnError` |
| l12 | `net/LoopbackTransport.cpp` | a send to nobody is reported as refused | test_netwire, `testWhatIsTooBigOrNothingIsRefusedAndWhatIsLostIsNotAnError` |
| l13 | `net/LoopbackTransport.cpp` | the endpoint limit is not enforced | test_netwire, `testThereAreOnlySoManyEndpoints` |
| l14 | `net/LoopbackTransport.cpp` | received bytes are not counted | test_netwire, `testCountersAddUp` |
| l15 | `net/LoopbackTransport.cpp` | sent bytes are not counted | test_netwire, `testWhatIsTooBigOrNothingIsRefusedAndWhatIsLostIsNotAnError` |

## What the first pass left alive, and what was done

The first pass of this list ran against the tests of the step commits and left these alive. Each is either a test added in the closing commit (the mutant then dies, and the pass above is the second one) or an argued equivalent.

| Id | What it breaks | What was done |
|---|---|---|
| h05 | the claim is never dropped (a destroyed host keeps its bindings) | equivalent: the key is overwritten by the next first claim (`g_liveClaims == 0` takes the first-claimant branch), so clearing it when the last claim goes is hygiene that nothing reads |
| n33 | the encoder accepts a slot past the table | equivalent: `WriteBits(slot, 4)` refuses a slot of 16 or more by its own fit check, so the encoder answers false either way |
| n32 | the encoder has no payload cap | equivalent: `WriteBits(payload.size(), 8)` refuses a 256-byte payload by its own fit check one statement later, so the encoder answers false either way (the explicit check is the documented refusal) |

Six mutants of the first run were not mutants (`h07` to `h09` did not apply or did not build because of the string concatenation they wrote, `n19`, `n24` and `n32` left an unused name that WERROR refuses): they were corrected and run again, and are in the table above in their final form.

## The statement sweep

One statement (one line ending in `;`) deleted at a time from the functions of round 1 whose behaviour a replay, a hash or a packet depends on: all of `TickInputProvider.cpp`, `net/LoopbackTransport.cpp`,
`net/TickCommand.cpp` and `net/BitStream.cpp`, `SimulationHost.cpp`'s `BindingsKey`, `ClaimBindings` and `~LiveHost`, and the two places `RecordingSession.cpp` installs a provider and the one that asks it.

239 statements: **121 killed by a suite, 107 do not build** (a deleted declaration, a deleted `return` of a function that returns a value: the compiler refuses them), **11 alive** after the second pass. The first pass left 19 alive:

| Statement | File and line (of the commit the sweep ran on) | First pass | What was done |
|---|---|---|---|
| `if (packet.slot >= kMaxSlots) return false;` | `net/TickCommand.cpp:54` | alive | equivalent: `WriteBits(slot, 4)` refuses a slot of 16 or more by its own fit check, so the encoder answers false either way |
| `if (count < 1 or count > kMaxRedundancy) return false;` | `net/TickCommand.cpp:55` | alive | equivalent: a count of 0 fails the next statement's `newestTick < count - 1` (or the 4-bit fit of `count - 1` for a newest tick of the largest value) and a count of 17 fails the fit of 16 in four bits |
| `out = InputPacket{};` | `net/TickCommand.cpp:76` | alive | test added: a refused body decode leaves the caller's packet empty (`testADecodeThatRefusesLeavesNothingBehind`) (now killed:test_netwire) |
| `out = InputPacket{};` | `net/TickCommand.cpp:114` | alive | test added: the same for a refused datagram decode (now killed:test_netwire) |
| `if (m_failed) return false;` | `net/BitStream.cpp:65` | alive | equivalent: `WriteVarUint`'s guard repeats the one `WriteBits` begins with, which refuses the first group |
| `if (m_failed) return false;` | `net/BitStream.cpp:80` | alive | equivalent: `WriteRange`'s guard repeats `WriteBits`'s, and a range of one value writes `WriteBits(0, 0)`, which refuses first |
| `if (m_failed) return;` | `net/BitStream.cpp:88` | alive | test added: a failed writer's `AlignToByte` does not move the bit count (`testAFailedStreamStaysFailedInEveryCallAndANullBufferIsRefused`) (now killed:test_netwire) |
| `if (m_failed) return false;` | `net/BitStream.cpp:95` | alive | test added: a failed writer's `WriteBytes` writes nothing (same case) (now killed:test_netwire) |
| `if (size != 0 && data == nullptr) return fail();` | `net/BitStream.cpp:97` | alive | test added: three bytes from a null buffer are refused and not read (same case) (now killed:test_netwire) |
| `if (m_failed) return 0;` | `net/BitStream.cpp:138` | alive | equivalent: after a failed read `ReadBits` returns 0, which ends the first group with the value the guard returns, and a later group fails on its own |
| `fail();   // a tenth group that goes on` | `net/BitStream.cpp:153` | alive | test added: ten continuation bytes are refused as a failure, not read as 0 (`testAVarintThatNeverEndsAndAnInvertedRangeAreFailuresOfTheReader`) (now killed:test_netwire) |
| `if (m_failed) return lo;` | `net/BitStream.cpp:162` | alive | equivalent: a failed reader's `ReadBits` returns 0 and the sum is `lo` |
| `fail();` | `net/BitStream.cpp:164` | alive | test added: an inverted range fails the reader (same case) (now killed:test_netwire) |
| `return lo;` | `net/BitStream.cpp:165` | alive | equivalent: the `fail()` before it makes every later read return 0 without moving, and `lo + 0` is the value it returns (its neighbour, the `fail()`, is killed) |
| `if (m_failed) return lo;` | `net/BitStream.cpp:169` | alive | equivalent: the same sum, `lo + 0` |
| `if (m_failed) return;` | `net/BitStream.cpp:178` | alive | equivalent: `ReadBits` is sticky, so the padding read after a failure returns 0 and changes nothing |
| `std::lock_guard<std::mutex> lock(g_liveMutex);` | `SimulationHost.cpp:50` | alive | unobservable here: the mutex guards the claim against two threads building hosts at once, which a host is not built from (Input is not thread safe either) and no suite does; a TSan run with two threads would see it |
| `std::lock_guard<std::mutex> lock(g_liveMutex);` | `SimulationHost.cpp:67` | alive | unobservable here: the same mutex in the destructor |
| `return true;` | `RecordingSession.cpp:81` | alive | test added: a session handed both a replay path and a record path replays and records nothing over it (`testTheSessionMakesTheProviderItsKindOfRunNeeds`) (now killed:test_replay) |

Everything else of the 239 statements was killed by a suite or does not build: the full list is `sweep.jsonl` in the evidence folder on the cloud box and is reproduced by `sweep.py`.

## What this does not hold

- The wire's own statements are held by `test_netwire` alone, and nothing outside it calls them yet: a wrong byte there does not move a replay, a hash or a game. Round 2 and 3 add the callers.
- The mutants were run with GCC 13.3 in Release. A mutant that is undefined behaviour (`n14`, a reader with no bound) was killed by an assertion or an abort here, and might be silent under another compiler: the suite's own bounds cases are what hold that, not this table.
- `SimulationHost.cpp`'s mutex is held by nothing (above).
- Not mutated: the rest of the constructor of `SimulationHost` (its statements were moved by HU17 C6 and are held by source-text cases that this round did not touch; the plugin line is `w16` to `w18`) and of `HotReloadEngine` (the module load, the copies, the watcher; its `unload` is `w15`).
- The statement sweep above ran on the commit before the review pass: the line numbers are that commit's. The statements the pass added or changed (`Push`, `BeginTick`, `AdvanceFloor`, `SetUp`'s refusal, the two null guards, `unload`'s guard, the constructor's plugin line) are covered by `w01` to `w24`, which delete or alter each of them.

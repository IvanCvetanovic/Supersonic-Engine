# S26 round 2, review pass: the mutants of what the review pass changed or held

Wave 5, lane C, 22 December 2026, on `345ab20` (the review pass's fixes) with the tests of that commit, then of the commit that added the case `r09` asked for. The harness is `mutate.py` (`S26_MUTANTS=mutants3`),
the list is `mutants3.py`, each mutant is ONE textual change to ONE file of a scratch worktree (`git worktree add --detach /tmp/w5-mut-s26`, a Release tree with the editor, the plugin and the headless program off)
and `patches/r01.patch` to `patches/r10.patch` are the mutants as `git diff`. Round 2's own 88 mutants and its sweep are `README-round2.md` and are not repeated.

**What the review pass changed in code, and so what is mutated:** one statement of `LockstepSession::handleSync` (the echo is kept only for a stamp that is a time, and only when it is newer: `r01` to `r04`), and nothing else
in `src/`. Every other fix was a test, a comment or a document. The pure functions whose bits a pinned value depends on (`NetRandom`, `LinkSimulator`'s pipeline, `NetClock`'s arithmetic, `SyncPacket`'s codec) were not
edited, so the statement sweep of round 2 (`sweep-round2.jsonl`, 418 statements) is the sweep of them and no new one was run. The cases the review pass added that DESCRIBE what the engine does (`test_simdriver`'s
`testAStallHistoryChangesWhenATickRunsAndNotWhatItComputes`, the proof's other cadence, the start past the provider's window, the MTU case) have no mutant of the engine's to kill: the real driver's H1 is the control of
the first (the same comparison, on the one scene that breaks it, differs in 6 of 6 stall histories, so the comparison can fail), and the others are held by the bounds they state.

**One mutant lived (`r09`) and it was a finding:** the header and the card say that a `Send` that drops a datagram does not pump the link, and no case held it. A link pumped only by the traffic through it
delivers at other times if it does, so the claim was a statement about what the cloud's proof measures and nothing held it. `testASendPumpsOnlyForADatagramItHoldsAndNotForOneItDrops` now does (a held datagram due at 1,000
microseconds is still held after a `Send` of one over the MTU at 1,500, and is released by the next `Send` that holds one).

| Id | File | What it breaks | Caught by |
|---|---|---|---|
| r01 | `LockstepSession.cpp` | a sync stamp past NetClock::kMaxMicros may be the echo (one stamp of 2^64 - 1 pins the echo for ever) | killed: test_netlink, `testAStampThatIsNotATimeCannotPinTheEcho` |
| r02 | `LockstepSession.cpp` | a stamp of exactly kMaxMicros is not a time | killed: test_netlink, `testAStampThatIsNotATimeCannotPinTheEcho` |
| r03 | `LockstepSession.cpp` | a stamp one past kMaxMicros is a time | killed: test_netlink, `testAStampThatIsNotATimeCannotPinTheEcho` |
| r04 | `LockstepSession.cpp` | a doubled sync moves the echo's receive time to its copy's arrival | killed: test_netlink, `testADoubledSyncKeepsTheReceiveTimeOfItsFirstArrival` |
| r05 | `LockstepSession.cpp` | the sync interval is exclusive (a sync one microsecond late) | killed: test_netlink, `testASyncComesAtLeastEverySyncInterval` |
| r06 | `LinkSimulator.cpp` | a reorder chance with no reorder delay is not counted | killed: test_netlink, `testReorderingDelaysTheChosenAndLetsTheRestOvertake` |
| r07 | `NetClock.cpp` | Reset takes the counters of accepted and refused samples back | killed: test_netlink, `testTheEstimateIsTheSampleWithTheLeastRoundTrip` |
| r08 | `LinkSimulator.cpp` | a link is not pumped by the Send that held a datagram (only Receive pumps) | killed: test_netlink, `testADefaultProfileIsAPerfectLinkAndTheCountersSayWhatHappened` |
| r09 | `LinkSimulator.cpp` | a Send pumps first, even for a datagram the link then drops | ALIVE in the first run (no case held it); a case was added, and now killed: test_netlink, `testASendPumpsOnlyForADatagramItHoldsAndNotForOneItDrops` |
| r10 | `LinkSimulator.cpp` | Receive does not pump the link first | killed: test_netlink, `testTheReceivePathIsTheInnerTransportsAndTheNoRouteCountIsToo` |

10 mutants: 9 killed by the first run's tests and 1 (`r09`) killed after a case was added; none alive, none that does not build.

## What this does not hold

- The mutants were run with GCC 13.3 in Release, against `test_netlink` alone.
- `r05` holds the sync interval's edge only with the ack and resend intervals pushed out of the way (the edges of those two have cases of their own).
- Nothing here ran a socket, a second process or a clock: round 3's.

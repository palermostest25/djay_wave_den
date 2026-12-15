# Working on djay Wave

- **Work directly on `main`: no other branches, no pull requests.** Commit to `main` and push, so the owner can test from `main`.
- Releases: bump `project(DjayWave VERSION ...)` in `app/CMakeLists.txt`, run the "Test and build djay Wave" workflow with
  `release_tag` (e.g. `v1.0.1`) to build and draft, then with `publish_tag` to publish it as the latest full release
  (never a pre-release: the updater reads the latest full release).
- Windows is the priority platform; the Mac is for debugging only. Never install anything on the owner's Mac.
- Build and test locally: `cmake -S app -B app-build -G Ninja && cmake --build app-build && QT_QPA_PLATFORM=offscreen ctest --test-dir app-build`.
- `probe/` and the probe workflow run djay on a GitHub Windows runner (free djay: no OSC). Results are the workflow run's artifact; older results are kept in the tags `probe-results-2026-12-04` and `probe-bridge-results-2026-12-05`.
- Test data: `app/tests/data/djay-library.db` is the probe's real djay library (hot cues 1-3 on "Wave Probe 124");
  `osc-capture-mac.jsonl` is a real OSC capture from djay 6.0.1 on the owner's Mac.
- Don't change palermostest25/rkbx_wave_den (Rekordbox Wave): it's the reference this app was ported from.
- Start with AGENTS.md (the full guide for any agent: rules, build, architecture, release), then HANDOVER.md (what is known about djay and the state of each release). START_HERE.md is the original brief and is out of date.

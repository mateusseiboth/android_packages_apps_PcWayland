# PcWayland: notes for agents

- Never run `m`/`lunch`/Soong here. Tests: `make -C native test` (C++ core and the Wayland server driven by a
  real client over a socketpair), `make -C native memcheck` (valgrind), `core/run_tests.sh` (Kotlin core),
  `python3 -m unittest discover -s tests` (strings), `tools/typecheck_native.sh` (android/ against the NDK and
  the tree's headers), `tools/typecheck.sh` (Kotlin against a previous build's framework.jar). JVMs at -Xmx1.5g.
- TDD: test first (`native/tests/test_*.cc` with `check.hh`, `core/tests/*Test.kt`), see it fail, then code.
- Layers: `native/core` plain C++ (no Wayland, no Android), `native/wl` the protocol (libwayland-server, the
  `Scene` interface toward Android), `native/android` the presenter (ASurfaceControl, AHardwareBuffer, JNI).
  Kotlin: `core/` plain, `src/` Android glue only.
- Everything in `native/wl` and the presenter runs on the compositor thread; other threads use
  `Compositor::post`. SurfaceFlinger callbacks only post to the TaskQueue.
- The handle built for dmabufs mirrors minigbm's `cros_gralloc_handle`; `android/importer.cc` static_asserts
  the layout. Change both together.
- pc-containerd's protocol is `packages/apps/PcTerminal/containerd/PROTOCOL.md` (other repo: do not edit it).
  The daemon talks only to uid % 100000 == 1000, hence `android.uid.system`.
- Tables over if/else (handler maps in xdg.cc, WindowActivity, WaylandView). Names start with an English verb
  or prefix. UI text: pt-BR in `res/values-pt`, English in `res/values`, no em dash, no design explanations.
- README in English, ending with Credits. Commits: no AI attribution lines.

# Peanut Studio

Read [AGENTS.md](../AGENTS.md) for the project contracts and the checks for each subsystem.

- Run `scripts\Setup.bat` from the repository root, then `xmake run` to start Studio. `xmake build peanut-cli` builds `peanut.exe`. Both require CUDA and OptiX. Only the separate `xmake run peanut-spheres` sphere demo supports CPU fallback.
- Keep the editor and CLI on the same RTX integrator and project loader. Preserve document identity, revision checks and the last successfully displayed frame on failure. Check GPU errors and wait for both sides of interop before releasing resources.
- Keep general-purpose framework changes in Peanut and Studio code in `src/`. The standalone sphere demo lives in `examples/spheres/`. Use the pinned submodules, not `git submodule update --remote`. Leave third-party sources unchanged.
- Follow the [editor checks](../docs/editor.md#回归检查) for projects, input, picking and real GPU output. For identity, indexing, transport and synchronization contracts, run the matching [Lean differential checks](../verification/README.md).

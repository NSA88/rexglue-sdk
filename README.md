# ReXGlue SDK · Fable II M4

This experimental runtime accompanies [Fable II Recomp M4](https://github.com/NSA88/Fable-2-Recomp/blob/experimental/m4-upstream/README.md). It targets CPU work per draw, the cost of handing commands to the GPU, and correctness when resources change during a frame. It includes game-specific code. Review those paths before adopting it for another title.

| Revision | Purpose |
| --- | --- |
| [@himdo’s SDK `bd4654f`](https://github.com/himdo/rexglue-sdk/commit/bd4654f50ca6a03ad2fd3376d42b724adabe039f) | Fixed official comparison point |
| [M4 SDK `9654eb9`](https://github.com/NSA88/rexglue-sdk/commit/9654eb9ab6584ad1e72ba5f6c13438666839da36) | [Full comparison, 124 changed paths](https://github.com/NSA88/rexglue-sdk/compare/bd4654f50ca6a03ad2fd3376d42b724adabe039f...9654eb9ab6584ad1e72ba5f6c13438666839da36) |
| [M3-Upstream SDK `d0e47be`](https://github.com/NSA88/rexglue-sdk/commit/d0e47bef139b3c6b32af4f83a298421338c01666) | [Only the last M4 step](https://github.com/NSA88/rexglue-sdk/compare/d0e47bef139b3c6b32af4f83a298421338c01666...9654eb9ab6584ad1e72ba5f6c13438666839da36) |
| [Game `0937f51`](https://github.com/NSA88/Fable-2-Recomp/commit/0937f51d783fd299e49558ff80773e4889d57f8f) | Pins the tested SDK through `thirdparty/rexglue-sdk` |

[Build](#build-the-paired-runtime) · [M4 changes](#what-m4-adds-to-m3-upstream) · [Full comparison](#other-differences-from-the-official-sdk) · [Defaults](#defaults-worth-checking) · [Credits](#credits-and-licenses)

## Build the paired runtime

Follow the [Windows prerequisites and checkout instructions](https://github.com/NSA88/Fable-2-Recomp/blob/experimental/m4-upstream/README.md#build-m4-on-windows) first. In an x64 Visual Studio developer command prompt, run these commands **from the game repository root**.

```bat
git rev-parse HEAD:thirdparty/rexglue-sdk
git -C thirdparty/rexglue-sdk rev-parse HEAD
tools\build_runtime_sdk.cmd Release
```

Check that the two revisions match before building. The [runtime wrapper](https://github.com/NSA88/Fable-2-Recomp/blob/experimental/m4-upstream/tools/build_runtime_sdk.cmd) runs SDK preparation, configures Ninja with Clang, enables D3D12 and Vulkan, builds the code generator and stages the package under `out\tooling\runtime-sdk\win-amd64`. It disables SDK tests in this build. The full game command `build.cmd -release fable_2` includes the SDK step. A separate SDK build is useful when checking runtime changes alone.

The game pins a **code commit**. Documentation commits on the branch may be newer. Keep the matching headers, runtime, plugin and generated game code together. For a different project, consult the [general ReXGlue documentation](https://github.com/rexglue/rexglue-sdk/wiki) and review title-specific paths first.

## What M4 adds to M3-Upstream

| Change | Why it matters | Invariant |
| --- | --- | --- |
| [Descriptor plans](src/graphics/vulkan/descriptor_set_bind_merge.h) | The four graphics sets have 16 possible pending masks. A small table describes the one or two contiguous runs, with no command for an empty mask. Both the N6 path and upstream option use the same merge checks. | Only masks `1010` and `1011` may bridge the vertex set. The layout and handles must be valid. Only the constants set takes dynamic offsets. No descriptor handle is cached by the table. |
| [Submission queue](src/graphics/vulkan/command_processor.cpp) | A sleeping worker needs a signal when work first appears. A blocked recorder needs a different signal when space becomes available. Separate condition variables and single-waiter notifications avoid waking an unrelated thread. | One recorder and one worker. Queue capacity, job order, publication checks, fences and the shutdown wake remain in place. Revisit this policy before adding producers or consumers. |
| [Recent pipelines](src/graphics/vulkan/recent_pipeline.h) | Under `FABLE_N8_VULKAN=1` for Fable II, each of 128 buckets remembers two entries. Alternating pipelines can share a bucket without evicting each other on every draw. Extra pointer storage is 1 KiB on x64. | Compare the complete key and load the currently published pipeline and layout. Clear both positions before clearing the map. A hash alone cannot authorize reuse. |
| [Shader storage](src/graphics/vulkan/pipeline_cache.cpp) | When a draw introduces both vertex and pixel shaders, publish them under one lock and notify the storage writer once. | Keep per-shader deduplication, vertex-before-pixel ordering and the existing flush protocol. No shader compilation is omitted. |

The old N6 implementation overlapped [upstream #68](https://github.com/himdo/rexglue-sdk/pull/68). The number of individual calls combined inside one run cannot establish an FPS improvement over upstream. The `secondary` field in `[n8-reuse]` counts second-slot hits, not time saved.

## Other differences from the official SDK

### Commands, synchronization and memory

- [Command stream](src/graphics/command_stream.h) and [processor](src/graphics/command_processor.cpp) group known linear register packets and skip padding at valid boundaries. Special and incomplete packets return to the ordinary decoder. `fable_ring_progress` writes back completed primary packets so the guest can see free space while a longer submission continues. Nested indirect offsets must never become the primary read pointer.
- [Idle handling](src/graphics/command_idle.h), ring wake-ups, interrupt dispatch, clock conversion and retrace pacing reduce repeated polls and unnecessary synchronization. Pending paints and completed visibility queries are checked before long waits. Guest time and display synchronization have separate responsibilities.
- [Guest memory watches](src/system/watch_runs.h) skip already covered page prefixes. CPU writes, raced staging copies and post-read data substitution invalidate affected tracking state. That prevents a cached fingerprint from hiding a newer vertex or texture upload.
- [Wait sets](src/system/wait_storage.h) validate counts and use inline storage for small lists. Event, APC, file-position and completion handling preserve observable state across waits and reads. [PPC frame helpers](include/rex/ppc/gpr_lr.h) handle bounded big-endian register transfers for translated callers.
- [Streaming](src/filesystem/devices/fable_stream_cache.h) treats the animation data, animation index and two named sound banks as immutable disc assets. Windows x64 can use mapped views with `FABLE_N5_STREAM=1`. With that path active, `FABLE_N8_STREAM=1` adds read-ahead hints for sequential bank reads. The hints never supply the guest bytes. A mapped read can still incur disk I/O. Scatter-read counters separate requested bytes from actual transfers.

### Rendering and presentation

| Area | Behavior and reason |
| --- | --- |
| [Vulkan state and uploads](src/graphics/vulkan) | Reuse unchanged viewports and index bindings. Batch vertex requests within a draw without spanning unused gaps. Check constant words bit-for-bit, including signed zero and NaN payloads. Revalidate residency after CPU writes or failed uploads. Keep a render pass open only where uploads require no new barrier. |
| [Render targets](src/graphics/vulkan/render_target_cache.cpp) | Plan compatible EDRAM row dumps together and precompute row arithmetic. Keep wrapped, shifted or discontinuous sources separate. Track resolves and view changes so HDR, depth and mip data cannot be silently reused under the wrong assumptions. Identical gamma updates can be suppressed. |
| [Visibility](src/graphics/vulkan/completed_queries.h) | Accumulate a guest Z-pass query across render passes and submissions. Exclude transfer draws and track failed work. Publish the result only when the destination and required counts are known. A valid zero must remain distinguishable from a pending query. |
| [Textures](src/graphics/pipeline/texture/swizzle.h) and [D3D12](src/graphics/d3d12) | Compose guest channel selectors with the host view. Invalidate graphics descriptor tables after a descriptor-heap switch while preserving root CBVs. Handle failed fence registration before waiting. These are relevant to [issue #286](https://github.com/himdo/Fable-2-Recomp/issues/286). Intel HD 5500 hardware validation remains open. |
| [HDR feedback](src/graphics/d3d12/texture_cache.cpp) | When HDR is enabled, matching previous-frame reads can use the float16 frontbuffer instead of clipping bright values in the guest copy. Validate format, size and swizzle. Rewrite descriptors for the redirected draw and the following draw. Mismatches retain the normal path. |
| [Pipeline creation](include/rex/graphics/pipeline_creation_queue.h) | Wait for the requested pipeline instead of the entire backlog. Failed creation must not publish a discard-only shader as usable. D3D12 storage keeps independent requests intact. Vulkan retains valid records across device filtering and separates portable records from driver-specific cache data. |
| [Vulkan cache](src/graphics/vulkan/n8_driver_cache.h) | Separate the 48 MiB live-copy limit from the 128 MiB persistence limit. The opt-in N8 path records build costs by device and driver and prioritizes expensive pipelines on preload. This trades startup work and disk space for potentially fewer stalls during play. |
| [Presentation](src/ui/vulkan/vulkan_surface.h) | Handle interrupted acquisition, same-size restoration, format selection and changing surface lists. A UI-only timeout can request a bounded retry. Coalescing an OS paint must not lose a guest wake. |
| [Fable II graphics](src/graphics/fable2) | The AVX2/F16C skinning path groups position and normal work while preserving packing and rounding. The shader depth-bias selection is parsed again when its setting changes. Terrain uses the upstream generator. These game-specific assumptions need review before reuse elsewhere. |

### Audio, input and profiling

- **[XMA](include/rex/audio/xma/transfer.h)** tracks bit positions, bounded packet transfers and guest ring ownership. Two alternating PCM slots carry decoder padding across logical frames, avoiding another assembly copy. [SDL output](src/audio/sdl/sdl_audio_driver.cpp) uses a coherent mix and optional aggregate counters. Stereo gain defaults to 100%. Values up to 200% use linked soft limiting to preserve left/right balance. A 160% setting is optional and changes the signal.
- **[Input](src/input/device_refresh.h)** reuses stable device order and scratch storage while still processing connection changes. Optional Windows paths support P2 joining with F6, per-player pad routing and an SDL mirror. With `FABLE_N6_F6=1`, the physical P2 Start join is disabled. Keep this option off when testing ordinary controller behavior.
- **[Frame recording](src/core/perf/frame_recorder.cpp)** reads wrapped rows in spans and groups totals to reduce allocations. Wait, vblank, I/O, edge, halo and GPU timing probes serve diagnosis. Detailed tracing can perturb the workload. Keep it consistent between runs. Device utilization, frame time and cumulative CPU time measure different things.

## Defaults worth checking

These are source defaults at the two pinned revisions. A configuration file, title check, compile guard or environment flag can change the active path.

| Vulkan option | Official | M4 | Scope |
| --- | --- | --- | --- |
| `vulkan_reuse_index_buffer_binding` | off | on | Reuse a compatible index binding |
| `vulkan_batch_vertex_buffer_requests` | off | on | Group a draw’s vertex requests |
| `vulkan_skip_unchanged_constants` | off | on | Avoid uploading identical constants |
| `vulkan_skip_unchanged_upload_barrier` | off | on | Avoid breaking a render pass for an unchanged upload |
| `vulkan_pipeline_driver_cache` | off | on | Reuse compatible driver cache data |
| `vulkan_skip_placeholder_on_wait` | off | on | Avoid the placeholder when the caller will wait for compilation |
| `vulkan_merge_descriptor_set_binds` | off | off | Legacy `FABLE_N6_DRAW=1` can also enable the guarded merge |
| `vulkan_batch_edram_dumps` | off | off | The local `FABLE_N6_COPY=1` path also supports compatible dumps |

Both versions default to asynchronous Vulkan submission and texture descriptor reuse. `FABLE_N8_SUBMIT` controls additional fence checks and timing. It is separate from the queue synchronization change. The local measurement enabled N8 Vulkan and submission options. A stock checkout does not inherit that profile.

## Verification and limits

The [unit tests](tests/unit) cover descriptor masks and offsets, forced pipeline collisions, query completion, command decoding, upload ranges, input ordering, audio transfers and memory watches. With SDK test dependencies present, configure a separate SDK build with `REXGLUE_BUILD_TESTS=ON`. The game wrapper sets it to off. See the [game-side measurements and limitations](https://github.com/NSA88/Fable-2-Recomp/blob/experimental/m4-upstream/README.md#what-we-measured) before drawing performance conclusions. A GPU-bound scene can show no gain even with less CPU work. For a complete list of paths, run `git diff --name-status bd4654f 9654eb9` in the SDK checkout.

## Credits and licenses

- [@himdo](https://github.com/himdo) maintains the [game SDK fork](https://github.com/himdo/rexglue-sdk). [@delta4o](https://github.com/delta4o) contributed presentation recovery, audio scheduling, frame recording, Vulkan batching and cache work, plus reviews of storage, visibility and synchronization changes. See [#61](https://github.com/himdo/rexglue-sdk/pull/61), [#65](https://github.com/himdo/rexglue-sdk/pull/65), [#68](https://github.com/himdo/rexglue-sdk/pull/68), [#69](https://github.com/himdo/rexglue-sdk/pull/69), [#76](https://github.com/himdo/rexglue-sdk/pull/76), [#78](https://github.com/himdo/rexglue-sdk/pull/78) and [#79](https://github.com/himdo/rexglue-sdk/pull/79).
- [@NSA88](https://github.com/NSA88) maintains the M4 integration. Critical-section polling, shader gradients, texture and vertex coherence, and pipeline-record validation already reached the pinned upstream baseline in [#80](https://github.com/himdo/rexglue-sdk/pull/80), [#81](https://github.com/himdo/rexglue-sdk/pull/81), [#83](https://github.com/himdo/rexglue-sdk/pull/83), [#84](https://github.com/himdo/rexglue-sdk/pull/84) and [#85](https://github.com/himdo/rexglue-sdk/pull/85).
- [@Graine25](https://github.com/Graine25) contributed the [viewport reuse work](https://github.com/rexglue/rexglue-sdk/pull/764). [@Elpenor-Maximus](https://github.com/Elpenor-Maximus) contributed [HDR frontbuffer feedback](https://github.com/NSA88/rexglue-sdk/commit/c0c610d3dc1ea0e141358cd90351df2dacc3d129).
- [@Vynx-Velvet](https://github.com/Vynx-Velvet) and [Fable2RE contributors](https://github.com/Vynx-Velvet/Fable2RE/commit/4a5de7dbef32df7384c9713a2d7fe42a470e02c6) provided the ring-progress reference and the audio probe. The latter carries its MIT attribution to RyzenDew and Fable2RE contributors. Retain the source notices.
- This SDK retains the [BSD 3-Clause license](LICENSE) and the original ReXGlue and Xenia notices. Third-party components retain their own licenses. The upstream project information and contributor list follow below. Upstream download badges refer to general ReXGlue builds.

---

> [!CAUTION]
> This project is in early development. Expect things to not work quite right and there to be significant changes and breaking public API updates as development progresses. Contributions and feedback are welcome, but please be aware that the codebase is still evolving rapidly.

<h1 align="center">
  <br>
  <a href="https://github.com/rexglue/rexglue-sdk">
    <img src="https://github.com/rexglue/rexglue-media/blob/main/ReX_Banner.png" alt="ReXGlue banner">
  </a>
  <br>
  <br>
  <a href="https://discord.gg/CNTxwSNZfT">
    <img src="https://img.shields.io/badge/Discord-Join%20Server-5865F2?logo=discord&logoColor=white" alt="Discord">
  </a>
  <a href="https://github.com/rexglue/rexglue-sdk/stargazers">
    <img src="https://img.shields.io/github/stars/rexglue/rexglue-sdk" alt="rexglue-sdk stargazers">
  </a>
</h1>

ReXGlue converts Xbox 360 PowerPC code into portable C++ that runs natively on modern platforms.

ReXGlue is heavily rooted on the foundations of [Xenia](https://github.com/xenia-project), the Xbox 360 emulator. Rather than interpreting or JIT-compiling PPC instructions at runtime, ReXGlue takes a different path: it generates C++ source code ahead of time, an approach inspired by [XenonRecomp](https://github.com/hedge-dev/XenonRecomp) and [rexdex's recompiler](https://github.com/rexdex/recompiler).

Latest SDK builds and releases are published on [GitHub Releases](https://github.com/rexglue/rexglue-sdk/releases). Join the [Discord server](https://discord.gg/CNTxwSNZfT) for updates and share what you have created.

## Builds

| Channel | CI | Download |
| --- | --- | --- |
| Release | [![win-amd64](https://github.com/rexglue/rexglue-sdk/actions/workflows/build-win-amd64.yaml/badge.svg)](https://github.com/rexglue/rexglue-sdk/actions/workflows/build-win-amd64.yaml) [![linux-amd64](https://github.com/rexglue/rexglue-sdk/actions/workflows/build-linux-amd64.yaml/badge.svg)](https://github.com/rexglue/rexglue-sdk/actions/workflows/build-linux-amd64.yaml) [![linux-arm64](https://github.com/rexglue/rexglue-sdk/actions/workflows/build-linux-aarch64.yaml/badge.svg)](https://github.com/rexglue/rexglue-sdk/actions/workflows/build-linux-aarch64.yaml) | [Latest stable](https://github.com/rexglue/rexglue-sdk/releases/latest) |
| Nightly | [![nightly](https://github.com/rexglue/rexglue-sdk/actions/workflows/nightly.yaml/badge.svg)](https://github.com/rexglue/rexglue-sdk/actions/workflows/nightly.yaml) | [Latest pre-release](https://github.com/rexglue/rexglue-sdk/releases?q=prerelease%3Atrue) |

## Quickstart

For quick start guide, full CLI reference, and config file options, see the [wiki](https://github.com/rexglue/rexglue-sdk/wiki).

# **Disclaimer**
ReXGlue is not affiliated with nor endorsed by Microsoft or Xbox. It is an independent project created for educational and development purposes. All trademarks and copyrights belong to their respective owners. 

This project is not intended to promote piracy nor unauthorized use of copyrighted material. Any misuse of this software to endorse or enable this type of activity is strictly prohibited.


# Credits

## ReXGlue
- [Tom (crack)](https://github.com/tomcl7) - Project Founder
- [Loreaxe](https://github.com/Loreaxe) - Linux Contributor
- [mystixor](https://github.com/Mystixor) - Windows Contributor
- [Graine25](https://github.com/Graine25) - Project Support
- [Carlos Estrague (mrcmunir)](https://github.com/mrcmunir) - Linux / ARM64 Contributor
- [sanjay900](https://github.com/sanjay900) - Linux / SDL Contributor
- [Toby](https://github.com/TbyDtch) - Project Support
- [Roxxsen](https://github.com/Roxxsen) - CI/CD Contributor

The list above is not exhaustive. Thanks to everyone in the ReXGlue community who contributes code, files issues, tests builds, and keeps the project moving.

## Very Special Thank You:
- [Project Xenia](https://github.com/xenia-project/xenia/tree/master/src/xenia) - Their invaluable work on Xbox 360 emulation laid the groundwork for ReXGlue's development. This project (and numerous others) would not exist without their hard work and dedication.
- [XenonRecomp](https://github.com/hedge-dev/XenonRecomp) - For pioneering the modern static recompilation approach for Xbox 360. A lot of the codegen analysis logic and instruction translations are based on their work. Thank you!
- [rexdex's recompiler](https://github.com/rexdex/recompiler) - The OG static recompiler for Xbox 360. 
- Many others in the Xbox 360 homebrew and modding communities whose work and research have contributed to the collective knowledge that makes projects like this possible.

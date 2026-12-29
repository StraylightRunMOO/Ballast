# Ballast

**Budget-constrained, out-of-core buffer residency for C.**
Because running out of RAM shouldn't be a terminal illness.

Ballast v0.1 is a synchronous, caller-owned fixed-block cache for immutable
weights, writable spill files, and arbitrary read/write callbacks. It does not
allocate, spawn threads, or depend on GGML.

- Explicit block leases: pin data until computation really finishes.
- Bounded pool, priority/next-use hints, LRU within equivalent hint classes.
- Dirty blocks survive failed writeback; failed loads never publish a cache hit.
- Short final blocks; borrowed source identity; checked capacities.
- Portable C99/C11 core, POSIX file adapter.

```c
#define BALLAST_IMPLEMENTATION
#include "ballast.h"
/* Supply your own bl_source callbacks and buffers. */
```

See [test_ballast.c](tests/test_ballast.c) for a complete in-memory example and
[stream.c](examples/stream.c) for file-backed access. A read-only lease exposes
a const data pointer; use writable only after acquisition with write=1.
Release before detaching a source. Flush/detach may fail; never discard the
pool or close a dirty source until the error is handled.

```sh
make STD=c99
make STD=c11 BUILD=build-c11
make BUILD=build-san CFLAGS='-O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer' test
./build/stream  # writes/reads a temporary 1 GiB file; ~16 MiB data arena
```

CMake also exports the build target ballast::ballast. Build the implementation
in exactly one translation unit. The POSIX adapter requires 64-bit off_t and
POSIX.1-2008 feature macros. It borrows the file descriptor.

## Budget and correctness contract

The caller reserves arena bytes plus slot metadata, pool object and external
I/O/compute workspaces. Occupied bytes are reported in whole blocks; the
entire arena is allocated even when empty. File-system page cache, driver
allocations and other programs are outside the core budget. A cache hit
requires the same live source object and block offset. Source identity is
not content-addressed. Serialize all interactions; callbacks cannot reenter.
Exclusive leases prevent concurrent access, including simultaneous reads of
the same block. Do not use an expired pointer or copy a lease. The cache
does not establish persistent transaction semantics; fsync is the caller's
responsibility. Counter exhaustion returns a recoverable status.

## Roadmap

- v0.2: multi-block transactional admission, asynchronous bounded prefetch
  with suspenders, per-class telemetry, cost-aware residency.
- v0.3: derived buffers and reference-counted immutable sources, tensor
  views and GGML/CUDA device memory adapters with fence-aware leases.
- v0.4: global physical memory budgets, checkpointing, admission and
  preemption; exact tiled attention and model streaming consumers.
- Research: adapter-aware scheduling, out-of-core diffusion and SQUINT.

MIT; see LICENSE.

### v0.2: groups and explicit admission

Use `bl_admit` to check a layer's complete working set before any I/O,
then `bl_acquire_group` with caller-owned request, lease and scratch arrays.
The operation publishes all leases or none, marks write leases dirty only on
success, and protects existing cache hits before loading misses. Successful
evictions, read traffic and writebacks are not rolled back. Admission is
not a reservation: serialize pool metadata calls.

`ballast_async.h` adds an opt-in POSIX worker and caller-owned bounded queue.
All foreground pool operations share its caller-owned mutex; hold leases
until actual device completion. Prefetch I/O currently runs under that mutex,
so it overlaps computation on existing leases, not other pool metadata calls.
Stop producers and drain the worker before detaching sources. Queue-full
returns BL_BUSY; inspect completion counters after stop. No hidden cache growth.

`ballast_ggml.h` is optional (C11 for upstream GGML headers). After trusted
registry initialization, enumerate devices with `bl_ggml_device_count` and
`bl_ggml_device_at`. Reported free memory is advisory, not a reservation.
`bl_ggml_stage` copies bytes from a valid pinned lease to a **preallocated**
contiguous non-view tensor; no quantization, backend allocation or guarantee
against GGML's internal errors. Checked against GGML commit
`1b7fc2e968acd728a254926a97e673ce375e0942`. On unified-memory machines, count
host and accelerator allocations against one physical budget rather than
adding reported free RAM and VRAM.

For an actual file-streaming probe on the Jetson:

```sh
make file-bench CFLAGS="-O3 -march=native"
./build/file-bench /path/to/model.gguf
```

Reports file bytes, peak cache occupancy (16 MiB cap), misses, elapsed time
and throughput. This reads a real file but does not control OS page-cache
state, measure GPU transfer or claim end-to-end model inference. Compare
warm/cold runs, record Jetson power mode, clocks and NVMe model separately.

### Optional Numberwang streamed GEMV

`ballast_numberwang.h` provides a C11, allocation-free adapter for a raw
read-only row-major signed INT8 matrix, with one symmetric weight scale.
The matrix occupies exactly `x.n * y.n` bytes in a `bl_source` (a file
adapter may specify a base offset). Use an arena block size that is an
integer multiple of the row size; a one-block cache is sufficient, and
the final block may be short. The f32 activation path does not quantize x;
the explicit i8 activation path uses Numberwang's exact integer dot
and independent caller-provided activation scale.

```c
#include "ballast_numberwang.h"

/* The initialized pool and immutable source outlive this operation;
 * x and y are caller-owned, contiguous Numberwang views. */
bl_nw_result result = bl_nw_gemv_i8_f32(
    &pool, &source, 1.0f, weight_scale, x, 0.0f, y);
if (result.storage != BL_OK || result.math != NW_OK) {
    /* Only y[0 .. result.rows_done) was committed.
     * Restore the output before retrying with nonzero beta. */
}
```

Synchronous CPU execution: acquire a tile, perform GEMV directly on its
leased bytes, release. No full matrix copy or dequantization buffer.
Shape/scale/alias errors are rejected before any I/O or output writes;
I/O errors return completed-prefix progress and release acquired leases.
Metadata, allocator and OS file cache are not included in the arena
occupancy statistic. No asynchronous CUDA or out-of-core model runtime
is implied. The source must remain stable and callbacks must not alias
input/output or reenter the pool. No changes to the C99 core API.

```sh
make test-numberwang NUMBERWANG_INCLUDE=../numberwang.h/include
make test-numberwang NUMBERWANG_INCLUDE=../numberwang.h/include BUILD=build-native CFLAGS="-O3 -march=native"
```

CI pins Numberwang D033 (`a76f212ac8e9287b9db09d1de695df91e9733a13`).
The optional tests exercise actual file-backed weights, both activation
paths, short tails, nonzero beta, injected I/O failure, no-read zero
scales, alias validation and a one-block resident cache. CMake users
can set `BALLAST_NUMBERWANG_INCLUDE` to enable the same test.

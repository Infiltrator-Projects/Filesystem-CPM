# CP/M native algorithm improvements

The replacement algorithm work preserved the v0.4.0 native format and pinned Common V2 interface and replaced the old qualification harness. The resulting [v1.0.0 runtime](https://github.com/Infiltrator-Projects/Filesystem-CPM/releases/tag/v1.0.0) is published; later source changes require their own qualification.

## Canonical inspiration

Digital Research CP/M 2.2 BDOS (brouhaha/cpm22, commit 01018abbccce0bdf4874b0b2ed1a048c5fcc2987, get_block) searches near a file's previous allocation and maintains a compact allocation vector. CP/M Plus uses directory hashing. The cpmtools implementation (lipro-cpm4l/cpmtools, e534e20c15973a9559e981efb498a102020e5db7) also caches directory and allocation information and provides explicit corruption diagnostics. The provider uses independently written C implementations; none of these are runtime dependencies.

- One bit per native block in both mounted and simulated allocation maps; the byte count is rounded up for partial bytes.
- Allocation prefers the logical predecessor's physical successor, then searches outward on either side, reserving every new allocation before mutation. Copy-on-write and full-disk fallback remain.
- Exact-key open-addressed name and extent indices, at most half full, with explicit collision checks. Per-file slot chains avoid whole-directory scans for metadata, authorization and extent operations. All state is geometry-sized and volume-local.
- Selective directory and DateStamper sector publication. Adjacent changed sectors can be coalesced on linear media. Read back changed spans after flush. Native skew is preserved.
- Stable file/extent identities take precise allocation deltas and recalculate affected file sizes. Namespace topology changes rebuild the validated index from the verified in-memory directory; mount, repair and explicit CHECK still read actual media independently. No cache alone can certify a medium.
- Optional Common host logger reports directory slot, offending field or allocation block and the error category without returning credentials or file contents. Ambiguous repair still refuses destructive guesses.

The mounted-session rollback snapshot remains native-format-neutral and retains original directory, DateStamper and full-disk overwritten data. No power-loss journal has been invented. Recovery after loss of the mounted session, physical original CP/M execution and real UEFI remain separate qualification. The Common caller must serialize overlapping operations within one volume; concurrent independent volumes are tested.

The replacement harness checks all 8192 directory slots, near-block allocation in both directions, corruption coordinates, cache divergence, bounded publication I/O, post-flush damage, full disk rollback, 200000 model operations, eight concurrent independent mounts, sanitizer and aggressive profiles and five independent cpmtools conventions, including skew and offset. Native CP/M user areas above 15 are tested internally; cpmtools CP/M 2.2 conventional exchange uses user areas accepted by its checker.

The v1.0.0 promotion retains the qualified implementation and replacement harness.

## Stable v1.0.0 promotion

The implementation at `bd28539bf8852f3185a9f78b894410bd07a14bc3` passed [qualification run 46226684257](https://github.com/Infiltrator-Projects/Filesystem-CPM/actions/runs/46226684257). This promotion changes documentation and version metadata, not the qualified provider C source or test harness. The original v0.4.0 release remains immutable. The final merged revision must pass the release workflow.

Independent replacement tests cover 200,000 model operations across four seeds, eight concurrent independent volumes and 16,000 mutation/read cycles, all five native CP/M conventions with cpmtools exchange, skew and offset regions, 8,192 directory slots, sparse files, full-disk overwrite and mounted-session rollback, post-flush metadata damage, sanitizer builds, aggressive native compilation and import-free freestanding compilation. The released v0.4.0 was also exercised by the replacement stress and concurrent harness.

On the PCW180 fixture the largest mount allocation fell from 1,082,528 to 10,134 bytes (99.06% reduction); mount reads from five to two and a 4,000-byte file read from eight to five. A stable-extent 4,096-byte overwrite in a full-sized 8,192-slot directory used two host reads and two host writes. These are fixture-specific resource measurements, not wall-clock or physical-media benchmarks.

One-bit allocation, near-block placement, exact-key hashed names and extent groups, per-file slot chains, changed-sector publication and incremental stable-extent accounting preserve native disk compatibility. Namespace topology changes rebuild the validated in-memory index; explicit CHECK independently reads and compares real media. No private on-disk journal is introduced.

Qualification boundary: original physical CP/M hardware, actual UEFI execution, power-loss rollback after loss of the mounted session, consumer configuration/credential integration and container decoding are separate or out of scope. Overlapping operations on one volume require caller serialization. Local Latitude qualification is not yet recorded.

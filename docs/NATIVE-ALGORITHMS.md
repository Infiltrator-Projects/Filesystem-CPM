# CP/M native algorithm improvements

The development branch preserves the v0.4.0 native format and pinned Common V2 interface. The old qualification harness is removed; all tests in this branch are independent replacement tests.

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

No release promotion is implied by this development documentation.

# CPM Common V2 migration

Native implementation and independent image exchange qualified for CP/M 2.2, CP/M Plus, P2DOS, ISX and Z-System. Native formatting, explicit diskdefs with skew or offset regions, up to 8192 directory entries, sparse file operations, attributes, passwords, both date systems, allocation, whole-volume defragmentation, scrub and full-disk overwrite with mounted-session rollback are implemented. Common V2 is the exclusive runtime interface. cpmtools is a test oracle only.

Separate qualification: original physical machines and UEFI execution, consumer configuration/credential UI, and container adapters. CP/M has no journal; ambiguous offline damage cannot be repaired by guessing original ownership, and power-loss rollback across remount is not claimed.

## Stable v1.0.0 promotion

The implementation at `bd28539bf8852f3185a9f78b894410bd07a14bc3` passed [qualification run 46226684257](https://github.com/Infiltrator-Projects/Filesystem-CPM/actions/runs/46226684257). This promotion changes documentation and version metadata, not the qualified provider C source or test harness. The original v0.4.0 release remains immutable. The final merged revision must pass the release workflow.

Independent replacement tests cover 200,000 model operations across four seeds, eight concurrent independent volumes and 16,000 mutation/read cycles, all five native CP/M conventions with cpmtools exchange, skew and offset regions, 8,192 directory slots, sparse files, full-disk overwrite and mounted-session rollback, post-flush metadata damage, sanitizer builds, aggressive native compilation and import-free freestanding compilation. The released v0.4.0 was also exercised by the replacement stress and concurrent harness.

On the PCW180 fixture the largest mount allocation fell from 1,082,528 to 10,134 bytes (99.06% reduction); mount reads from five to two and a 4,000-byte file read from eight to five. A stable-extent 4,096-byte overwrite in a full-sized 8,192-slot directory used two host reads and two host writes. These are fixture-specific resource measurements, not wall-clock or physical-media benchmarks.

One-bit allocation, near-block placement, exact-key hashed names and extent groups, per-file slot chains, changed-sector publication and incremental stable-extent accounting preserve native disk compatibility. Namespace topology changes rebuild the validated in-memory index; explicit CHECK independently reads and compares real media. No private on-disk journal is introduced.

Qualification boundary: original physical CP/M hardware, actual UEFI execution, power-loss rollback after loss of the mounted session, consumer configuration/credential integration and container decoding are separate or out of scope. Overlapping operations on one volume require caller serialization. Local Latitude qualification is not yet recorded.

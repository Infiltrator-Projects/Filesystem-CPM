# Filesystem-CPM

> **Provider format boundary.** CP/M 2.2, CP/M Plus, P2DOS, Z-System and ISX directory conventions belong to this one provider. Diskdefs, geometry, skew, user areas, native date and password modes are selectable native conventions, not separate shared objects. Retain the currently documented variant and qualification limits.

**Implementation complete — [v1.0.0 published](https://github.com/Infiltrator-Projects/Filesystem-CPM/releases/tag/v1.0.0).**

Native Common V2 CP/M filesystem provider. Recognizes Amstrad PCW180/720 boot specifications and compatible JCE-marked geometries. Explicit raw diskdefs are passed as the Common V2 provider options payload (format ID `cpm`); geometry, offsets, skew tables and grouped extents are interpreted inside the provider, not by consumers.

Hosted operations include native formatting, user-area namespace, file creation, deletion, rename, sparse reading and writing, truncation, labels, native allocation enumeration, sparse-aware allocation-order and whole-volume defragmentation and byte verification, metadata checking and allocated-block scrub. The CP/M 3 password-mode property `cpm.password` uses the optional scoped Common V2 credential callback; the password is never returned as metadata. CP/M Plus date records and native DateStamper records are supported at minute precision, using the documented UTC conversion convention.

Formatting variants: 1 PCW180, 2 PCW720, 4 explicitly configured raw disk, 5/6 dated PCW180/720, 7 explicitly configured DateStamper raw disk, 8 explicitly configured CP/M Plus or P2DOS date-record disk. Read-only and hosted builds share the native engine. The provider stages new data in unowned blocks and flushes before directory publication. On a full disk, existing allocated blocks can be overwritten with their exact original bytes retained for mounted-session rollback. Raw diskdefs support zero skew, offset regions within larger carriers, and up to 8192 directory entries. An interrupted publication can be rolled back under the surviving exclusive mount using its original directory/date snapshot.

Qualification includes bidirectional cpmtools exchange across CP/M 2.2, Plus, P2DOS, Z-System and ISX, including native DateStamper and CP/M Plus date records, conventional and skewed raw media, and full-volume failure-injection tests. Scope limits: no journal-based power-loss rollback across remount, no disk-image container decoder, no consumer UI integration for provider options/credentials, and no physical BOOT qualification. Ambiguous geometry and irreconcilable damage are refused.

[Manual](docs/CPM.pdf) · [Technical reference](docs/CPM-TECHNICAL-REFERENCE.md) · [Migration status](MIGRATION_STATUS.md) · [Native algorithms](docs/NATIVE-ALGORITHMS.md)

## Stable v1.0.0 promotion

The implementation at `bd28539bf8852f3185a9f78b894410bd07a14bc3` passed [qualification run 46226684257](https://github.com/Infiltrator-Projects/Filesystem-CPM/actions/runs/46226684257). This promotion changes documentation and version metadata, not the qualified provider C source or test harness. The original v0.4.0 release remains immutable. The final merged revision must pass the release workflow.

Independent replacement tests cover 200,000 model operations across four seeds, eight concurrent independent volumes and 16,000 mutation/read cycles, all five native CP/M conventions with cpmtools exchange, skew and offset regions, 8,192 directory slots, sparse files, full-disk overwrite and mounted-session rollback, post-flush metadata damage, sanitizer builds, aggressive native compilation and import-free freestanding compilation. The released v0.4.0 was also exercised by the replacement stress and concurrent harness.

On the PCW180 fixture the largest mount allocation fell from 1,082,528 to 10,134 bytes (99.06% reduction); mount reads from five to two and a 4,000-byte file read from eight to five. A stable-extent 4,096-byte overwrite in a full-sized 8,192-slot directory used two host reads and two host writes. These are fixture-specific resource measurements, not wall-clock or physical-media benchmarks.

One-bit allocation, near-block placement, exact-key hashed names and extent groups, per-file slot chains, changed-sector publication and incremental stable-extent accounting preserve native disk compatibility. Namespace topology changes rebuild the validated in-memory index; explicit CHECK independently reads and compares real media. No private on-disk journal is introduced.

Qualification boundary: original physical CP/M hardware, actual UEFI execution, power-loss rollback after loss of the mounted session, consumer configuration/credential integration and container decoding are separate or out of scope. Overlapping operations on one volume require caller serialization. Local Latitude qualification is not yet recorded.

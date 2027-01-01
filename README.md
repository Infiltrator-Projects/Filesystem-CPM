# Filesystem-CPM

## Offline engineering handbook

The [CP/M handbook](docs/CPM.pdf) explores **Extents and disk parameters**. Its 39 pages include a worked image, annotated source, field tables, I/O traces, recovery exercises and a linked index.

The lab pins the provider source at [9b227ccfcb63](https://github.com/Infiltrator-Projects/Filesystem-CPM/tree/9b227ccfcb639b4fb628fc4df66441eb42fe334a). It exercises the stated geometry. The project’s qualification limits still apply.

Save the original PDF and extract the attached `workshop.zip`. With the Linux development tools listed in the lab, run these commands from the checkout root using a fresh study directory.

```sh
mkdir study
pdfdetach -save 1 -o study/workshop.zip docs/CPM.pdf
cd study
unzip -q workshop.zip
sh run.sh
python3 construct.py empty
python3 construct.py example
cmp example.img specimen.img
```

The Python constructors use the recorded sector placements for this example. The separate compiled exercise calculates the layout through the formatter. Both work on new regular files without network access. See `START.txt` and `ORIGIN` in the attachment for prerequisites and source revisions.

## Mandatory original operating-system compatibility

**Modern implementation; original filesystem behaviour; complete native compatibility.** This is a binding engineering requirement for this provider, not a claim that qualification is already complete.

- The authoritative target is the original on-disk format and the original operating system(s) for each supported historical version and variant. Use original specifications, manuals, reference implementations and observed original-system behaviour; a modern driver or utility is an independent oracle, not a substitute for the original system.
- Media created or modified by the Common V2 provider must be recognised and usable by the original system, and original-system media must be usable by the provider. Verify bidirectional creation, reading, writing, modification, remounting and native checking/repair wherever applicable. For non-file formats, apply the equivalent native lifecycle and semantics.
- Preserve native signatures, structures, allocation rules, metadata, names, limits, feature flags, ordering, recovery semantics and variant boundaries. Implement every applicable original feature; do not invent unsupported features or silently substitute another format. Default to the original-compatible profile; later legitimate native variants must be explicitly selected where necessary.
- Better algorithms, caching, memory management, indexing, allocation and defragmentation are encouraged only when their externally observable behaviour and resulting media remain fully compatible. No private on-disk journals, reserved-field markers, proprietary extensions or modernised format semantics. Do not consume reserved space contrary to original rules.
- The production implementation remains the canonical Common V2 shared object; no kernel VFS/FUSE, external formatter or alternate production engine may substitute for it. External implementations may be used as independent test oracles only.
- Qualification must include original-system interoperability on genuine hardware or an authentic original OS running in emulation/virtualisation, including both media origins, native limits and variants, and applicable native recovery/maintenance. Record OS/version, geometry, exact source revision, operations, evidence and limitations. Modern-tool exchange, internal tests, packaging, and publication are separate evidence; none alone establishes original-system parity. Never weaken tests or report unsupported operations as successful.
- Treat any discovered incompatibility as a defect, even after a stable release. Keep implementation completion, original-system interoperability and release status distinct; explicitly record unverified scope and do not claim full compatibility before it is demonstrated.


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

## Native split-extent relocation recovery in 1.0.4

On linear PCW180 and PCW720 images, the driver verifies the entire staged payload before publishing any allocation pointer. A dense two-record move spanning distinct native directory sectors can commit its first record separately. At either boundary all live pointers still refer to readable data.

Only explicit `DEFRAG.RECOVER` can complete a displaced second extent. It requires a contiguous first extent, a unique candidate and an unowned continuation matching the complete current tail with zero-padded slack. CP/M records carry no transaction identifier. A stale identical staged copy can be indistinguishable from interrupted work. Recovery therefore leaves uniform fill, protected or sparse files, DateStamper volumes and ambiguous candidates untouched. Mount and ordinary repair never search for staged moves. General journal replay, torn directory sectors and original hardware qualification remain outside this test scope.

## Common V2 formatter choices

The default is PCW180. Indices 0 through 3 select PCW180, PCW720 and the
same pair with CP/M Plus timestamp records. The format selectors are 1,
2, 5 and 6. The probe identifies the disk geometry as 1 or 2. The timestamp
records are directory metadata. Formats requiring a caller-supplied
disk definition remain explicit options.

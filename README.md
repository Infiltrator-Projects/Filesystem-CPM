# Filesystem-CPM

Native Common V2 CP/M Plus filesystem provider. Recognizes standard Amstrad PCW180 and PCW720 boot specifications, as well as validated JCE-marked linear Amstrad geometries. Generic raw CP/M diskdefs cannot be safely inferred from an arbitrary unmarked image. The Common V2 contract does not supply an external disk definition.

Hosted implementation owns native formatting for PCW180/720, user-area namespace, file creation, writing, sparse reads and growth to 32 MiB, truncation, rename, removal, volume labels, allocation enumeration, extent mapping and dense-file defragmentation with byte verification. Both 8- and 16-bit allocation pointers and grouped logical extents are decoded natively. Freestanding reads and maps share the same engine.

CP/M has no journal. Data is staged in unowned blocks and flushed before directory publication; a failed publication fences the mounted session. Sparse file physical mappings are refused rather than inventing hole addresses. Password and date-stamped mutation, unmarked diskdefs/skew/container handling, complete interruption repair and BOOT integration remain outstanding. Independent cpmtools is a test oracle only. Consult exact-revision CI for qualification.

[Manual](docs/CPM.pdf) · [Technical reference](docs/CPM-TECHNICAL-REFERENCE.md) · [Migration status](MIGRATION_STATUS.md)

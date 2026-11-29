# Filesystem-CPM

Native Common V2 CP/M Plus provider for the explicitly JCE-marked linear PCW180 (180 KiB) geometry. User areas 00–15 are logical directories; CP/M does not have hierarchical directories.

Hosted operations implement native format, creation, writing, sparse reads and growth, truncate, rename, removal, allocation enumeration, extent mapping and dense-file relocation with byte verification. The freestanding profile reads and maps the same native structures. Data is staged in unowned blocks and flushed before directory publication; CP/M has no journal, so a failed directory publication fences the session rather than claiming atomic recovery. Independent cpmtools is used solely for qualification.

Scope remains bounded: alternate geometries, ambiguous raw images, password/timestamp mutation and physical BOOT integration are not qualified. Sparse file physical mappings cannot represent holes through the current extent ABI and are refused rather than fabricated. Refer to exact-revision CI for test results.

[Manual](docs/CPM.pdf) · [Technical reference](docs/CPM-TECHNICAL-REFERENCE.md) · [Migration status](MIGRATION_STATUS.md)

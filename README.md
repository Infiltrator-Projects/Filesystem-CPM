# Filesystem-CPM

Native Common V2 CP/M filesystem provider. Recognizes Amstrad PCW180/720 boot specifications and compatible JCE-marked geometries. Explicit raw diskdefs are passed as the Common V2 provider options payload (format ID `cpm`); geometry, offsets, skew tables and grouped extents are interpreted inside the provider, not by consumers.

Hosted operations include native formatting, user-area namespace, file creation, deletion, rename, sparse reading and writing, truncation, labels, native allocation enumeration, dense-file allocation-order defragmentation and byte verification, metadata checking and allocated-block scrub. The CP/M 3 password-mode property `cpm.password` uses the optional scoped Common V2 credential callback; the password is never returned as metadata. CP/M Plus date records and native DateStamper records are supported at minute precision, using the documented UTC conversion convention.

Formatting variants: 1 PCW180, 2 PCW720, 4 explicitly configured raw disk, 5/6 dated PCW180/720, 7 explicitly configured DateStamper raw disk. Read-only and hosted builds share the native engine. The provider stages new data in unowned blocks and flushes before directory publication. An interrupted publication can be rolled back under the surviving exclusive mount using its original directory/date snapshot.

Qualification includes cpmtools as an independent oracle for conventional and skewed raw media, plus native password/date and failure-injection tests. Scope limits: no journal-based power-loss rollback across remount, no sparse-hole extent mapping or relocation, no disk-image container decoder, no consumer UI integration for provider options/credentials, and no physical BOOT qualification. Ambiguous geometry and irreconcilable damage are refused.

[Manual](docs/CPM.pdf) · [Technical reference](docs/CPM-TECHNICAL-REFERENCE.md) · [Migration status](MIGRATION_STATUS.md)

# CPM Common V2 migration

Native PCW180 implementation owns format, namespace mutation, sparse reads and writes, allocation accounting and dense-file defragmentation through Common V2. No external formatter, kernel or legacy provider is used in production. The imported cpmtools source is the canonical reference and independent cpmtools is a test oracle.

Outstanding: alternate disk definitions, unmarked raw media identity, sector skew/container handling, password and timestamp mutation, complete interruption recovery and BOOT integration. Native format and relocation are confined to the explicitly identified PCW180 profile. Exact-revision CI must qualify each release.

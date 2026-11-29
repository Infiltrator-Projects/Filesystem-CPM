# CPM Common V2 migration

Native implementation and independent image exchange qualified for CP/M 2.2, CP/M Plus, P2DOS, ISX and Z-System. Native formatting, explicit diskdefs with skew or offset regions, up to 8192 directory entries, sparse file operations, attributes, passwords, both date systems, allocation, whole-volume defragmentation, scrub and full-disk overwrite with mounted-session rollback are implemented. Common V2 is the exclusive runtime interface. cpmtools is a test oracle only.

Separate qualification: original physical machines and UEFI execution, consumer configuration/credential UI, and container adapters. CP/M has no journal; ambiguous offline damage cannot be repaired by guessing original ownership, and power-loss rollback across remount is not claimed.

#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# cpmtools is used only as an independent media oracle, never in CPM.so.
set -eu
cd "$(dirname "$0")/.."
mkdir -p build/exchange
cd build/exchange
q=../qualify_cpm
lib=../CPM.so
firmware=../freestanding/CPM.so
dd if=/dev/urandom of=one.bin bs=1 count=19021 status=none
dd if=/dev/urandom of=two.bin bs=1 count=8119 status=none
for os in 2.2 3 p2dos zsys isx; do
    cat > diskdefs <<EOF
diskdef independent
 seclen 512
 tracks 40
 sectrk 9
 blocksize 1024
 maxdir 64
 skew 0
 boottrk 1
 os $os
end
EOF
    selector=4
    case "$os" in 3|p2dos) selector=8;; 2.2) selector=7;; esac
    "$q" "$lib" --image format 184320 diskdefs "native-$os.img" "$selector"
    "$q" "$lib" --image put 184320 diskdefs "native-$os.img" /03/FIRST.BIN one.bin
    fsck.cpm -n -f independent "native-$os.img"
    cpmcp -f independent "native-$os.img" 3:first.bin extracted.bin
    cmp one.bin extracted.bin
    cpmcp -f independent "native-$os.img" two.bin 4:second.bin
    "$q" "$firmware" --image get 184320 diskdefs "native-$os.img" /04/SECOND.BIN extracted.bin
    cmp two.bin extracted.bin
    rm -f "foreign-$os.img"
    mkfs.cpm -f independent "foreign-$os.img"
    truncate -s 184320 "foreign-$os.img"
    cpmcp -f independent "foreign-$os.img" one.bin 3:first.bin
    "$q" "$lib" --image get 184320 diskdefs "foreign-$os.img" /03/FIRST.BIN extracted.bin
    cmp one.bin extracted.bin
    "$q" "$lib" --image put 184320 diskdefs "foreign-$os.img" /04/SECOND.BIN two.bin
    fsck.cpm -n -f independent "foreign-$os.img"
    cpmcp -f independent "foreign-$os.img" 4:second.bin extracted.bin
    cmp two.bin extracted.bin
    echo "PASS: independent bidirectional $os exchange"
done
# Independent non-linear sector ordering, nonzero image offset.
cat > diskdefs <<'EOF'
diskdef independent
 seclen 128
 tracks 80
 sectrk 26
 blocksize 1024
 maxdir 64
 skew 6
 boottrk 2
 offset 4096
 os 2.2
end
EOF
"$q" "$lib" --image format 270336 diskdefs skew.img 4
"$q" "$lib" --image put 270336 diskdefs skew.img /31/SKEW.BIN one.bin
fsck.cpm -n -f independent skew.img
cpmcp -f independent skew.img 31:skew.bin extracted.bin
cmp one.bin extracted.bin
cpmcp -f independent skew.img two.bin 2:second.bin
"$q" "$firmware" --image get 270336 diskdefs skew.img /02/SECOND.BIN extracted.bin
cmp two.bin extracted.bin
echo "PASS: independent skew and nonzero offset exchange"
rm -f diskdefs

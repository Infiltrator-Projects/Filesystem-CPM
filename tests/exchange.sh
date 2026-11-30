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
# fsck.cpm can report errors even when its exit status is zero.
check_media() {
    if ! fsck.cpm -n -f independent "$1" > fsck.log 2>&1; then
        cat fsck.log
        return 1
    fi
    cat fsck.log
    if grep -qi 'error:' fsck.log; then
        echo "Independent fsck reported an error on $1" >&2
        return 1
    fi
}
dd if=/dev/urandom of=one.bin bs=1 count=19021 status=none
dd if=/dev/urandom of=two.bin bs=1 count=8119 status=none
dd if=/dev/urandom of=record-one.bin bs=128 count=149 status=none
dd if=/dev/urandom of=record-two.bin bs=128 count=64 status=none
for os in 2.2 3 p2dos zsys isx; do
    one=one.bin; two=two.bin
    if [ "$os" = 2.2 ]; then one=record-one.bin; two=record-two.bin; fi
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
    "$q" "$lib" --image put 184320 diskdefs "native-$os.img" /03/FIRST.BIN "$one"
    check_media "native-$os.img"
    cpmcp -f independent "native-$os.img" 3:first.bin extracted.bin
    cmp "$one" extracted.bin
    cpmcp -f independent "native-$os.img" "$two" 4:second.bin
    "$q" "$firmware" --image get 184320 diskdefs "native-$os.img" /04/SECOND.BIN extracted.bin
    cmp "$two" extracted.bin
    rm -f "foreign-$os.img"
    case "$os" in
        3|p2dos) mkfs.cpm -f independent -t "foreign-$os.img";;
        *) mkfs.cpm -f independent "foreign-$os.img";;
    esac
    truncate -s 184320 "foreign-$os.img"
    cpmcp -f independent "foreign-$os.img" "$one" 3:first.bin
    "$q" "$lib" --image get 184320 diskdefs "foreign-$os.img" /03/FIRST.BIN extracted.bin
    cmp "$one" extracted.bin
    "$q" "$lib" --image put 184320 diskdefs "foreign-$os.img" /04/SECOND.BIN "$two"
    check_media "foreign-$os.img"
    cpmcp -f independent "foreign-$os.img" 4:second.bin extracted.bin
    cmp "$two" extracted.bin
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
"$q" "$lib" --image put 270336 diskdefs skew.img /07/SKEW.BIN record-one.bin
check_media skew.img
cpmcp -f independent skew.img 7:skew.bin extracted.bin
cmp record-one.bin extracted.bin
cpmcp -f independent skew.img record-two.bin 2:second.bin
"$q" "$firmware" --image get 270336 diskdefs skew.img /02/SECOND.BIN extracted.bin
cmp record-two.bin extracted.bin
echo "PASS: independent skew and nonzero offset exchange"
rm -f diskdefs

#!/bin/bash
# Dùng: sudo ./run_tests.sh   (chạy từ thư mục tests/, sau khi đã make driver)
cd "$(dirname "$0")" || exit 2
[ "$(id -u)" = 0 ] || { echo "Cần sudo"; exit 2; }
KO=../sbpipe.ko
fail=0

gcc -O2 -Wall -Wextra -pthread -o test_sbpipe test_sbpipe.c || exit 2
if lsmod | grep -q '^sbpipe '; then rmmod sbpipe || exit 2; fi
dmesg -C
insmod "$KO" || exit 2
udevadm settle

./test_sbpipe || fail=1

printf '\n=== %s ===\n  Yêu cầu : %s\n  Các bước: %s\n  Mong đợi: %s\n' \
  "TC14 rmmod khi dang mo" "Còn file mở thì rmmod bị từ chối" "mở sbpipe0 rồi rmmod" "rmmod thất bại"
exec 3<>/dev/sbpipe0
if rmmod sbpipe 2>/dev/null; then echo "TC14 rmmod khi dang mo: FAIL"; fail=1
else echo "TC14 rmmod khi dang mo: PASS"; fi
exec 3>&-

printf '\n=== %s ===\n  Yêu cầu : %s\n  Các bước: %s\n  Mong đợi: %s\n' \
  "TC15 go sach" "Gỡ module không để lại gì" "đóng file, rmmod, kiểm tra /dev, sysfs, /proc/devices" "không còn dấu vết sbpipe"
if rmmod sbpipe && ! ls /dev/sbpipe* >/dev/null 2>&1 &&
   [ ! -e /sys/class/sbpipe ] && ! grep -q sbpipe /proc/devices
then echo "TC15 go sach: PASS"
else echo "TC15 go sach: FAIL"; fail=1; fi

printf '\n=== %s ===\n  Yêu cầu : %s\n  Các bước: %s\n  Mong đợi: %s\n' \
  "TC16 dmesg" "Không oops, BUG, WARNING" "lọc dmesg của cả lần chạy" "không có dòng lỗi"
dmesg > dmesg.log
if grep -E 'BUG|WARNING|Oops|general protection|Call Trace' dmesg.log
then echo "TC16 dmesg: FAIL"; fail=1
else echo "TC16 dmesg: PASS"; fi

exit $fail

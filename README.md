# sbpipe

Character device driver hoạt động như pipe: `/dev/sbpipe0`, `/dev/sbpipe1`.
Nền tảng đã dùng: máy ảo Ubuntu x86-64 (VMware), Linux 7.0.0-56-generic.

## Cấu trúc
- `sbpipe.c`, `Makefile`: driver
- `simplebuf.c`: mã gốc từ bài thực hành
- `tests/test_sbpipe.c`: test TC01-TC13, TC17, TC18
- `tests/run_tests.sh`: chạy toàn bộ test, gồm cả TC14-TC16
- `tests/final_*.log`: log lần chạy cuối; `tests/bug_*.log`: log bản lỗi cố ý

## Biên dịch và nạp
    sudo apt install build-essential linux-headers-$(uname -r)
    make
    sudo insmod sbpipe.ko          # tham số capacity, mặc định 4096 (dùng >= 64)
    ls -l /dev/sbpipe0 /dev/sbpipe1
    sudo rmmod sbpipe

## Chạy test (mã thoát 0 khi tất cả đạt)
    make
    sudo tests/run_tests.sh

Stress chạy 60 giây. Script xóa dmesg (`dmesg -C`) trước khi nạp module.

## Bản lỗi cố ý (ngủ khi giữ lock)
    make clean && make KCFLAGS=-DBUG_SLEEP_LOCKED
    sudo tests/run_tests.sh        # TC04, TC05, TC13 phải FAIL
    make clean && make             # quay về bản đúng

Nên chụp snapshot máy ảo trước khi chạy bản lỗi.

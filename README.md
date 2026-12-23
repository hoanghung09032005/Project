# sbpipe
Họ tên: Hoàng Minh Hưng, MSV 23020820.

Character device dạng pipe cho Linux.
Module `sbpipe.ko` tạo hai thiết bị `/dev/sbpipe0` và `/dev/sbpipe1`, mỗi thiết bị là một ring buffer
có tham số `capacity` mặc định 4096 byte có lock và wait queue riêng.



## Môi trường đã dùng

Ubuntu 26.04.1 LTS (x86-64) trên VirtualBox, kernel 7.0.0-48-generic, 4 CPU, gcc 15.2.0.

## Cấu trúc

- `driver/`: mã nguồn module (`sbpipe.c`, `Makefile`)
- `tests/`: `sbpipe_test.c` (test chức năng T01 đến T14), `stress.c` (stress test), `run_tests.sh` (chạy tất cả)

## Cài công cụ

```
sudo apt update
sudo apt install -y build-essential linux-headers-$(uname -r)
```

## Biên dịch

```
cd driver
make
```

## Nạp và gỡ module

```
sudo insmod sbpipe.ko
sudo chmod 666 /dev/sbpipe0 /dev/sbpipe1
sudo rmmod sbpipe
```

Đổi kích thước buffer (64 đến 1048576 byte):

```
sudo insmod sbpipe.ko capacity=8192
```

## Chạy bộ test

```
./tests/run_tests.sh
```

Script tự biên dịch driver và test, nạp và gỡ module, chạy stress 60 giây, kiểm tra dmesg, rồi thoát với mã 0
nếu tất cả đạt. Log được ghi vào thư mục `logs/`.

Chạy nhanh (stress 10 giây):

```
STRESS_SECS=10 ./tests/run_tests.sh
```

## Kiểm tra bộ test bắt được lỗi

Bản buggy bỏ lock trong read và write, có thể làm kernel oops. Chạy trong máy ảo và reboot sau khi chạy.

```
BUGGY=1 ./tests/run_tests.sh
```

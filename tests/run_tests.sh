set -u
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
SECS="${STRESS_SECS:-60}"
TARGET=all
TAG=good
if [ "${BUGGY:-0}" = 1 ]; then TARGET=buggy; TAG=buggy; fi

LOGDIR="$ROOT/logs"
TS="$(date +%Y%m%d-%H%M%S)"
mkdir -p "$LOGDIR"
LOG="$LOGDIR/run-$TAG-$TS.log"
DLOG="$LOGDIR/dmesg-$TAG-$TS.log"
exec > >(tee "$LOG") 2>&1

FAILS=0
step() {                                # step "tên bước" lệnh...
    local name="$1"; shift
    if "$@"; then echo "[PASS] $name"; else echo "[FAIL] $name"; FAILS=$((FAILS + 1)); fi
}

sudo -v || exit 2
sudo rmmod sbpipe 2>/dev/null
BASE=$(sudo dmesg | wc -l)              # mốc dmesg: chỉ xét các dòng mới sinh ra sau đây

echo "== moi truong =="
uname -r
echo "CPU: $(nproc)"
echo "kieu driver: $TAG, stress: $SECS giay"
date

build() {                               # biên dịch driver, không được có warning hay error
    local blog="$LOGDIR/build-$TAG-$TS.log"

    ( cd "$ROOT/driver" && make clean >/dev/null 2>&1 && make "$TARGET" ) > "$blog" 2>&1 &&
        ! grep -qiE "warning|error" "$blog" && [ -f "$ROOT/driver/sbpipe.ko" ]
}
build_tests() {
    ( cd "$ROOT/tests" &&
      gcc -Wall -Wextra -O2 -pthread -o sbpipe_test sbpipe_test.c &&
      gcc -Wall -Wextra -O2 -pthread -o stress stress.c ) 2>&1
}
load() {                                # load [capacity=N]
    sudo insmod "$ROOT/driver/sbpipe.ko" "$@" || return 1
    for _ in $(seq 30); do              # chờ udev tạo xong hai node thiết bị
        [ -e /dev/sbpipe0 ] && [ -e /dev/sbpipe1 ] && break
        sleep 0.1
    done
    sudo chmod 666 /dev/sbpipe0 /dev/sbpipe1
}
unload() { sudo rmmod sbpipe; }
gone() {                                # module không để lại gì sau khi gỡ
    sleep 0.5
    ! lsmod | grep -q '^sbpipe' && [ ! -e /dev/sbpipe0 ] && [ ! -e /dev/sbpipe1 ] &&
        [ ! -d /sys/class/sbpipe ] && ! grep -q sbpipe /proc/devices
}
t_rmmod_busy() {                        # R11: còn file mở thì rmmod phải bị từ chối
    exec 9</dev/sbpipe0 || return 1
    if sudo rmmod sbpipe 2>/dev/null; then exec 9<&-; return 1; fi
    lsmod | grep -q '^sbpipe' || { exec 9<&-; return 1; }
    exec 9<&-
    unload && gone
}
t_bad_capacity() {                      # capacity không hợp lệ thì insmod phải thất bại và không để lại gì
    ! sudo insmod "$ROOT/driver/sbpipe.ko" capacity=32 2>/dev/null && gone
}
t_functional() {                        # đạt khi in đủ dòng TONG (test bị kill giữa chừng thì không tính là đạt)
    local out
    out="$(timeout 300 "$ROOT/tests/sbpipe_test" 2>&1)"
    local rc=$?
    echo "$out"
    [ $rc -eq 0 ] && echo "$out" | grep -q "^TONG: 14 test, 0 that bai"
}
t_stress() {                            # stress chạy song song trên cả hai thiết bị
    "$ROOT/tests/stress" "$SECS" /dev/sbpipe0 > "$LOGDIR/stress0-$TAG-$TS.log" 2>&1 &
    local p0=$!
    "$ROOT/tests/stress" "$SECS" /dev/sbpipe1 > "$LOGDIR/stress1-$TAG-$TS.log" 2>&1 &
    local p1=$!
    wait $p0; local r0=$?
    wait $p1; local r1=$?
    cat "$LOGDIR/stress0-$TAG-$TS.log" "$LOGDIR/stress1-$TAG-$TS.log"
    [ $r0 -eq 0 ] && [ $r1 -eq 0 ]
}
t_dmesg_clean() {                       # dmesg phát sinh trong lần chạy không có BUG, WARNING, Oops...
    local bad
    sudo dmesg > "$DLOG"
    bad=$(tail -n +$((BASE + 1)) "$DLOG" | grep -E "BUG|WARNING|Oops|Call Trace|general protection|kernel panic")
    [ -z "$bad" ] || { echo "$bad"; return 1; }
}

echo "== bien dich =="
step "build driver (khong warning/error)" build
step "build test (khong warning/error)" build_tests

echo "== chuc nang (capacity mac dinh 4096) =="
step "nap module" load
step "test chuc nang T01-T14" t_functional
step "R11: rmmod bi tu choi khi con file mo; sau khi dong thi go sach" t_rmmod_busy

echo "== chuc nang (capacity=128) =="
step "nap module capacity=128" load capacity=128
step "test chuc nang T01-T14 voi capacity=128" t_functional
step "go module" unload
step "go sach sau khi unload" gone
step "capacity=32 bi tu choi, khong de lai gi" t_bad_capacity

echo "== stress nhieu luong =="
step "nap module" load
step "stress: 4 ghi + 4 doc tren moi thiet bi, $SECS giay" t_stress
step "go module" unload
step "go sach sau khi unload" gone

echo "== dmesg =="
step "dmesg khong co oops/BUG/WARNING" t_dmesg_clean

echo
echo "KET QUA: $FAILS buoc that bai"
echo "log: $LOG ; dmesg: $DLOG"
[ "$FAILS" -eq 0 ]

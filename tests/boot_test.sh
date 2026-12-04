#!/bin/sh
# Boots the image without a display, types at the prompt through the serial
# port and checks what comes back. The last line reboots, which ends QEMU.

img=${1:-build/z.img}

out=$(
    {
        sleep 4
        printf '"%%d\\n", 6 * 7;\r'
        sleep 1
        printf 'I64 Sq(I64 n)\r{\rreturn n * n;\r}\r'
        sleep 1
        printf '"sq=%%d fib=%%d\\n", Sq(12), Fib(20);\r'
        sleep 1
        printf 'I64 zero = 0; "%%d\\n", 1 / zero;\r'
        sleep 1
        printf 'I64 Deep(I64 n) { return Deep(n + 1) + 1; }\r'
        printf 'Deep(0);\r'
        sleep 1
        printf 'while (1) { }\r'
        sleep 1
        printf '\003'
        sleep 1
        printf 'Oops;\r'
        printf '"still %%s\\n", "alive";\r'
        sleep 1
        printf 'Reboot;\r'
        sleep 1
    } | timeout 60 qemu-system-x86_64 -drive format=raw,file="$img" \
        -display none -serial stdio -monitor none -no-reboot 2>&1
)

printf '%s\n' "$out"
echo "----"

status=0
check() {
    if printf '%s' "$out" | grep -qF -- "$1"; then
        echo "ok    $1"
    else
        echo "FAIL  $1"
        status=1
    fi
}

check "MiB free"
check "42"
check "sq=144 fib=6765"
check "divide by zero"
check "Stack overflow."
check "Break."
check "undefined name 'Oops'"
check "still alive"
exit $status

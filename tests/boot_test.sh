#!/bin/sh
# Boots the image (a disk, or a CD when the second argument is "cdrom")
# without a display and types at the prompt through the
# serial port, which also carries everything the windows print. Each step
# waits for the text it expects, so a slow machine only makes it slower.

img=${1:-build/z.img}
if [ "$2" = cdrom ]; then
    media="-cdrom $img -boot d"
else
    media="-drive format=raw,file=$img"
fi
dir=$(mktemp -d)
mkfifo "$dir/in"

qemu-system-x86_64 $media -display none -serial stdio \
    -monitor none -no-reboot < "$dir/in" > "$dir/out" 2>&1 &
qemu=$!
exec 3> "$dir/in"
trap 'kill $qemu 2>/dev/null; [ $status = 0 ] || tail -c 1500 "$dir/out"; rm -rf "$dir"' EXIT

status=0

# Type a line.
say() {
    printf '%s\r' "$1" >&3
}

# Wait up to 30 seconds for some text to come back, or as many seconds as
# the second argument says.
expect() {
    tries=0
    limit=$((${2:-30} * 10))
    until grep -qaF -- "$1" "$dir/out"; do
        tries=$((tries + 1))
        if [ $tries -gt $limit ]; then
            echo "FAIL  $1"
            status=1
            return
        fi
        sleep 0.1
    done
    echo "ok    $1"
}

expect "MiB free"
expect "Z> "

say '"six times seven is %d\n", 6 * 7;'
expect "six times seven is 42"

# A function typed over several lines.
say 'I64 Sq(I64 n)'
say '{'
say 'return n * n;'
say '}'
say '"sq=%d fib=%d\n", Sq(12), Fib(20);'
expect "sq=144 fib=6765"

# Mistakes come back to the prompt.
say 'I64 zero = 0; "%d\n", 1 / zero;'
expect "divide by zero"
expect "Back to the prompt."    # keys typed before this are dropped
say 'I64 Deep(I64 n) { return Deep(n + 1) + 1; }'
say 'Deep(0);'
expect "Stack overflow."
say 'while (1) { }'
sleep 1
printf '\003' >&3
expect "Break."
say 'Oops;'
expect "undefined name 'Oops'"

# A second window compiles a function while this one is busy in a loop.
say 'Spawn("I64 Cube(I64 n) { return n * n * n; } \"cube is ready\\n\";"); I64 k; for (k = 0; k < 3000000; k++) { } "%d loops, cube=%d\n", k, Cube(3);'
expect "cube is ready"
expect "3000000 loops, cube=27"

# The new window has the keyboard now. Close it from its own prompt.
say '"in the second %s\n", "window";'
expect "in the second window"
say 'Exit;'
sleep 1

# Draw functions run inside the window manager, which must survive them.
say 'I64 frames = 0; U0 Count(I64 w, I64 h) { frames++; Circle(w / 2, h / 2, 10, 14); }'
say 'DrawIt(&Count); Sleep(1000); DrawIt(0); "drew %d\n", frames > 5;'
expect "drew 1"
say 'U0 Stuck(I64 w, I64 h) { while (1) { } }'
say 'DrawIt(&Stuck);'
expect "took too long"
say 'U0 Crash(I64 w, I64 h) { I64 z = 0; z = 1 / z; }'
say 'DrawIt(&Crash);'
expect "The draw function failed"
say 'U0 Wait(I64 w, I64 h) { GetChar; }'
say 'DrawIt(&Wait);'
expect "cannot wait for a key"

say 'Lines; "still %s\n", "alive";'
expect "still alive"

# Letters are numbers: the abjad, and the calculation of the nim.
say 'Nim("shams", "khalid");'
expect "= 645   remainder by nine: 6"
expect "attacker (the first) wins 40"

# A name left to the game of Life: the same fate at every boot.
say 'Fate("nwr");'
expect "Night 11: it has set. A tqaf of 11"
say 'Fate("khalid");'
expect "From night 648 it returns every 6 nights"

# Life judged by Life: the gates measured on a floor of gliders, then ten
# nights of a name's jadwal, 1368 meetings each. Slow without KVM.
say 'Hukm("nwr");'
expect "the messenger arrives   1000   nor"
expect "Tuesday    al-Ahmar    XOR   0110"
expect "Friday     al-Abyad    XNOR  1001"
expect "Night 10 of the jadwal: nothing is left" 300
expect "13680 meetings on the big floor, 438840 of its nights, for 360 verdicts"
expect "Every verdict is the one the rule gives"

# A sugar followed for 120 days: the same days at every boot.
say 'Sugar("opal");'
expect "= 39"
expect "Day 4: under the ridge"
expect "Day 27: the last needle. Day 120: she holds 100 alone"

say 'Reboot;'
sleep 1
exit $status

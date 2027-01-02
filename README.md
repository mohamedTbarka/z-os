# Z

A small operating system written from scratch for x86-64 PCs. It boots from
its own boot sector into 64-bit mode, runs everything in ring 0 in a single
address space, and its prompt is a compiler: each line you type is turned
into machine code and executed. Programs run as tasks, each in its own
window.

![Bab running in Z: a glider gun of the game of Life feeds an AND gate and a NOR gate, and the gates judge a second game of Life.](docs/bab.gif)

`Bab;` above builds logic gates out of gliders in Conway's game of Life and
uses them to run the game of Life of a name.

A bootable ISO is on the [releases page](https://github.com/mohamedTbarka/z-os/releases):
`qemu-system-x86_64 -m 128 -cdrom z.iso -boot d`. The
[website](https://mohamedtbarka.github.io/z/) shows the other programs, and
[how the prompt compiles a line](https://mohamedtbarka.github.io/z/compiler.html).

## Build and run

Needs `gcc`, `nasm`, `ld`, `make` and `qemu-system-x86_64`.

    make run         # boot in QEMU, full screen (make run VIEW= for a window)
    make test        # compiler tests, run as a normal Linux program
    make boot-test   # boot without a display and drive the prompt over serial

`make iso` writes `build/z.iso`, a bootable CD image for other virtual
machines (it also needs `python3`). Give the machine a 64-bit processor,
BIOS firmware rather than UEFI, and 64 MiB of memory or more.

Z uses the largest video mode that fits the display it is built for,
1920x1080 unless told otherwise:

    make clean && make iso RES=2560x1440

From 840 lines up, each pixel Z draws covers a square of 2x2 or more on the
display, so that the 8x8 characters stay readable: on 1920x1080, programs
see a screen of 960x540.

In VMware the screen follows the window: Z drives the VMware display
adapter (SVGA II) and answers the host as the VMware Tools would, so that
when the window changes size, so does the screen, and the windows on it
shrink or move to stay in view.
`Resolution(1280, 720);` sets a size by hand; elsewhere it returns 0 and
the screen keeps the mode it booted in.

At the prompt:

    Help;
    Mandel;
    "%d\n", Fib(20);
    I64 Sq(I64 n) { return n * n; }
    "%d\n", Sq(12);

Programs to look at:

- `Edit("hello");` is a text editor for ZC, in the terminal it is called
  from: colours, indentation, find, and F5 to save, compile and run, an
  error bringing the cursor to its line. Saved files go to the khzana, on
  the hard disk, when there is one (below). The sources of the programs Z starts with are kept in the kernel,
  so `Edit("lila");` opens Lila itself, and F5 recompiles it. `Files;`
  lists everything, `Run("hello");` runs a file, `Type("hello");` prints
  it, and `tools/zsend.py /dev/ttyS0 --get hello` copies it to Linux.
  `Keep("session");` writes what was typed at the prompt of that terminal
  into a file, the statements that compiled and in their order: what was
  tried by hand becomes a program to tidy with Edit and run again.

- `Khzana;` shows your files on the hard disk. Buried treasure, they say
  in Morocco, is guarded by djinn: here the treasure is your files, kept
  by two of the mlouk. `Disks;` lists the disks (ATA in PIO mode, the IDE
  disks of QEMU and VMware). `Format(1);` prepares disk 1, once; it
  refuses a disk that starts with a boot sector, Z's own or another
  system's. From then on, every file Edit saves is buried within two
  seconds and dug up at the next boot, and the Chorfa check each one's
  fingerprint every minute. 64 slots of 256 KiB, and a file takes up to
  32 of them (8 MiB); `Forget("x");` removes one. The directory is
  written twice, one copy whole before the other is touched, each sealed
  with its fingerprint: if the power is cut in the middle of one, the
  next boot reads the other and writes the damaged one again. In VMware: Settings, Add, Hard Disk, type IDE, a new disk
  of 1 GB. `make run` gives QEMU `khzana.img` (64 MiB, outside `build/`)
  as disk 1.

- `Azima("doc.pdf");` reads a PDF, as a conjuration. An *'azima* is the
  formula that calls a spirit and binds it to answer: Azima weighs the
  title of the document in the abjad, draws the circle, the eight lines and
  the square of its number (Buduh when the square will not close), names
  the king of the day, and one of the mlouk answers. It recites the pages
  in its colour, headings in gold and pictures as seals, until Esc
  releases it. The text comes from `kernel/pdf.c`: the objects of the
  file, its compressed streams (inflate is written there too), its fonts
  and their maps to Unicode, and each page played far enough to know
  where every letter falls. Accents show, since Z now loads the whole
  8x8 font of the video ROM, code page 437. Arrows, PgUp, PgDn: lines,
  screens, pages; `G` goes to a page, `F` finds words, accents or not.
  A scan with no text layer has nothing to recite.

- Files from Windows or Linux land on the desktop. Bouderbala listens on
  the second serial port; what arrives there becomes an icon, a sealed
  scroll for a PDF and a sheet for a text, and is buried in the khzana.
  A double click opens it, in Azima or Edit; `Open("x");` does the same,
  `Desk("x");` puts an icon on the desktop or takes it away. Texts in
  UTF-8 get their accents in Z's letters. See "Files from outside" below.

- `Mlouk;` shows the daemons of Z, named after the spirits of the Gnawa
  lila. Each one is a task without a window, started at boot, with one job
  for the whole system that follows its nature in the tradition. Its
  lozenge, in its colour, sits in the top bar, and what it says shows
  there for a few seconds; `Diwan;` keeps the last 64 things said.

  | Mlk | In the lila | In Z |
  |---|---|---|
  | Chamharouch | king and judge of the djinn | supervisor: brings back a daemon that falls after 1, 4, then 9 s, and banishes it at the fourth fall in a minute |
  | Jilali | white, opens the lila | opens things at their hour: `At("23:00", "Lila;");`, `In(60, "Sky;");`, `Jobs;` |
  | Bouderbala | the patched cloak | buries each file saved with Edit in the khzana, on disk, and digs them all up at boot; without a disk, sends them to Linux piece by piece over the serial port, where `tools/zsend.py PORT --keep DIR` writes them down; takes in the files sent to the second serial port and lays them on the desktop |
  | Moussa | blue, the sea | walks the heap every 2 s: a program that writes past its `MAlloc` breaks the next header, and he says where |
  | Hammou | red, the knife | names a window that eats over 90% of the processor for 20 s; with `Knife(1);`, cuts it after a minute |
  | Mimoun | black | a night veil when nobody has typed for a while (`Night(60);`); a key lifts it and does nothing else |
  | Chorfa | green, the lineage | a fingerprint of every page of the kernel's code and constants, read again every 10 s, and of every file in the khzana, read again every minute |
  | Mira | yellow, joy | plays music for everyone: `Sing("D4 F4 G4 A4*");`, `Quiet(1);` |
  | Malika | violet, perfume | an incense burner on the desktop; the smoke takes the colour of whoever spoke last. She keeps the icons of the desktop: a click chooses, a double click opens |
  | Aicha | the river | stirs `Rand` with the clock cycle counter at each key and mouse move, so it is no longer the same at every boot |

  `Release("Mira");` dismisses one and `Summon("Mira");` calls it back.
  A daemon of your own is a ZC function that loops for ever:
  `Mlk("Mine", &Mine, 11, "what it does", "C5 D5");` and Chamharouch
  starts it and watches over it.

- `Jelbana;` flies POKER JELBANA, drawn with lines, past a listener at
  0.55 times the speed of the waves. Wavefronts crowd ahead of it and spread
  behind; the pitch on the speaker and the colour of the text follow the
  Doppler effect, computed from the moment the sound now heard was sent.
  `m` mutes it.

- `Jadwal;` weaves the table of a word: a grid of cells, each with its
  number, where the lines of the grid are cords that cross over and under or
  turn back at walls as the letters decide. The cords are traced and
  coloured; the determinant of the link is computed from the Goeritz matrix
  and, for order 3, checked against Kauffman's bracket summed over all
  states and taken at A = e^(i pi/4). With the plain weave it is Kirchhoff's
  number of spanning trees (192 for 3 x 3, 100352 for 4 x 4).

- `Ldoun;` melts lead by Ricci's flow, the fire of Perelman's proof of
  Poincare's conjecture. A spell, they say, is read in lead poured into
  water: the lump shows the binding, and is poured again until it comes out
  smooth. Here the lump is a space of three dimensions turned on a lathe
  (each point of a line carries a sphere), and the flow is computed exactly
  for such a space: round parts shrink, thin necks close, and a neck about
  to close is cut and capped, which is Perelman's surgery. Every piece ends
  as a round drop that closes to a point, so the space was the 3-sphere;
  unless the knife had to open a ring (S2 x S1), where a cord never closes:
  the tqaf. A round drop of radius r lasts r^2/4, and the lowest curvature
  only rises (Hamilton): both are checked as it runs.

- `Jnoun;` pours a name on a floor of 80 x 50 tiles and leaves it to
  Conway's game of Life. Each letter throws a handful of jnoun, placed by
  its abjad value and coloured for one of the seven kings of the djinn; a
  newborn follows the king of most of its three parents, and today's king
  takes the births no one wins. The colours never change who lives, so a
  name has one fate: nothing left (the binding is undone), a floor that no
  longer moves (a tqaf), or a floor that returns every p nights. The return
  is found by comparing each night, tile by tile, with a floor kept at
  nights 1, 2, 4, 8... (Brent). Salt laid with the mouse is a tile no jinn
  takes, and it is the one thing that changes a fate. No rule reads every
  fate without running it, since Life can carry out any computation and
  nothing decides whether a program halts; this room has walls, so its
  answer always comes. `Fate("m7md");` gives the fate in words.

- `Bab;` is the gate: Conway's game of Life judged by Conway's game of
  Life. On a floor of 62 x 72 a king's gun (Gosper) sends a glider every
  thirty nights, and jnoun cross its road as gliders on two lanes. A jinn
  that meets a messenger is gone with him, so the messenger arrives only if
  neither jinn came (NOR) and the jinn of the far lane only if the near one
  cleared his road (AND). NOR makes every gate: the seven gates of logic
  are given to the seven kings and measured on the floor. Then a name is
  written on a jadwal of 6 x 6 tiles closed into a ring, which lives by
  Conway's rule with no one counting: each tile is judged in seven
  sittings, six of a sorting network that stands the living neighbours
  first and Shamhurish's for the verdict, NOR(4th, NOR(3rd, AND(alive,
  2nd))). That is 1368 meetings of gliders for one night of the jadwal,
  and every verdict is compared with the rule. The machine only carries
  each answer to the next meeting. `Hukm("m7md");` says it in words.

- `Chfa;` is for Opal, a cat of ten who takes insulin twice a day. Her
  sugar is followed minute by minute with Bergman's minimal model, and the
  insulin she can still make with the model of Topp: it grows back while
  the sugar stays between 100 and 250, and over 250, the ridge, the sugar
  burns it. The needle carries her under the ridge, with a dose read again
  every three days as a vet reads it, until she holds 100 alone; `n` takes
  the needle away and she goes back over. A second cat starts elsewhere
  with the same insulin, and the gap between them obeys g' = -(p1 + X) g,
  so it only shrinks: one curve, whatever the start. The seven kings keep
  the hours, and since 12 hours is 5 by seven, each holds the needle twice
  a week. It is a picture and not a dose. `Sugar("opal");` says it in words.

- `Hjab;` folds the paper of a word: a polygon whose sides the word sews
  together in pairs. The program finds which closed surface that makes
  (sphere, torus, Klein bottle, projective plane...) from its Euler
  characteristic and its homology, read off the two boundary maps, and
  says whether the paper has two sides or only one.

- From the *Shams al-Ma'arif* of al-Buni, as Edmond Doutte read it in
  *Magie et religion dans l'Afrique du Nord* (Algiers, 1909; page numbers
  are his):
  - `Raml;` is the geomancy of the sand, khatt ar-raml. Sixteen lines of
    points, odd or even, give four mothers; daughters, nieces, witnesses,
    judge and reconciler follow by adding figures line by line, which is the
    exclusive or of four bits. The judge always has an even number of points,
    and the screen says why.
  - `Zairja;` is a wheel of letters after the zairja of Sidi Bel Abbes, patron
    of Marrakech: each letter of a question turns the inner wheel by its
    abjad value and the letter under it comes out, like the rotor of a
    cipher machine. Only the idea; Ibn Khaldun's procedure is lost to us.
  - `Buduh;` turns and mirrors the square of 15, whose even corners spell
    b-d-w-h, and counts every 4 x 4 square of 34: 7040, or 880 up to turns
    and mirrors, the number Frenicle de Bessy found in 1693.
  - `Manazil;` sets the 28 letters on the 28 mansions of the moon, the 14
    luminous letters in gold, and places tonight's moon from the clock.
  - `Nim("m7md", "3li");` weighs two names by the calculation of the nim
    (abjad sum, remainder by nine, a rule of odd and even) and counts how
    often the rule favours the attacker. `Kings;` lists the seven kings of
    the djinn of the days; `Mlouk;` names the king of the day, who presides
    when he is one of the mlouk (Chamharouch on Thursday, Mimoun on
    Saturday).

- `Programs;` lists every program, `About("Lila");` tells what one is and
  which keys it takes, and F1 opens that page for the program in the window
  in front.

- `Knots;` is the cord of eleven knots of the tradition, each undone with a
  verse of the last two suras. Every knot is a closed braid (the trefoil, the
  figure-eight, up to the torus knot 8_19); its Jones polynomial is computed
  from Kauffman's bracket, a sum over all 2^n ways of opening the crossings.
  You pass the cord the other way at a crossing until V(t) = 1, which no
  knotted curve of 22 crossings or fewer has. Writhe, determinant and
  three-colourability are shown, and the fewest passes that can do it.

- `Salt;` is a ring of salt against the jinn, by homology. A wall round the
  sleeper has gaps and a jinn is walking in; you lay grains to close the
  ring. The salt and stone are a cubical complex: the program builds the two
  boundary matrices over the field of two elements, reduces them, and shows
  b0 (pieces) and b1 (rings), checked against V - E + F and against the
  number of rooms a flood from the edge cannot reach (Alexander duality).

- `Lila;` is the Gnawa night of the seven colours as a Markov decision
  process. The spirits of the tradition are called in order (Jilali in white,
  Bouderbala, Sidi Moussa in blue, Bacha Hammou in red, Sidi Mimoun in black,
  Lalla Aicha, the Chorfa in green, Lalla Mira in yellow); each is restless,
  listening or appeased, and six acts (rhythm, jawi incense, veil, gift,
  orange-flower water, calling the next spirit) lead to the next state by
  chance. The program solves Bellman's equation by value iteration in front
  of you, shows the value and best act of all 24 states, and the worth of
  each act where you stand. Keys 1 to 6 act, `a` lets the best play run the
  night, `r` starts another, `v` solves again. A guembri line plays on the
  speaker and quickens through the night; `m` mutes it. The names, colours and order
  are the tradition's; the probabilities are invented for the program.

- `Talisman;` draws the magic square of a word, as scholars from Baghdad to
  Fes did: the letters are numbers (the abjad; type them as in Moroccan chat,
  `m7md`, or `=786` for a number), their sum is what every row, column and
  diagonal of the square adds up to. Orders 4, 5, 7, 8 and 9 are built over
  finite fields, from two orthogonal Latin squares that are shown beside the
  square; every square is checked by adding up its lines. Left and Right
  change the order, Up the digits (as written from Cairo eastward, or ours),
  Esc leaves.
- `Riad;` is a night walk in the courtyard of a Moroccan house: arcades of
  lobed arches, walls tiled with zellige that Z lays itself before the walk
  begins, a fountain, orange trees, lanterns and a tune on the speaker (`m`
  silences it). Arrow keys walk and turn.
- `Zellige;` draws the star patterns of Islamic geometric art the way they
  are constructed: a tiling of polygons, then two lines from the middle of
  every edge, then the glaze. Tiling, angle and colours are drawn by lot.
  Space asks for another one.
- `Mosque;` is a walk in three dimensions through a hall of striped horseshoe
  arches, to the mihrab on the far wall. Arrow keys walk and turn.
- `Sky;` works out, from the date in the machine's clock, tonight's moon, the
  date in the Islamic calendar (the arithmetic one), the prayer times of twelve
  cities (Muslim World League angles) and the direction of Mecca. Left and
  Right change city, `+` and `-` its offset from UTC. `SkyPrint;` gives the
  same figures as text.

`Top;` shows what is running, in the manner of htop: processor and memory
meters, then one line per task with its share of the processor. Up and Down
choose a task, `k` ends it, `q` leaves. `Spawn("Top;");` keeps it in a window
of its own.

`Ramadan;` is a game: dates fall from the night sky over a mosque. Catch them
on the plate with the mouse or the Left and Right keys; a falling crescent is
worth five, and three dates on the ground end the evening.

`Ask;` is an oracle in the manner of TempleOS: write what is on your mind,
and the instant of each key you press picks a passage of the Quran.

`Hira;` is a walk in the manner of the After Egypt game of TempleOS: a pilgrim
climbs Jabal al-Nour by night to the cave of Hira, jumping the stones that roll
down the path. At the cave the first revealed verses appear, and Enter opens
`Ask`.

The keyboard starts in AZERTY; `KbdUs;` switches to QWERTY, `KbdFr;` back.

A terminal keeps the last 1000 lines that went off its top: the mouse wheel
or Shift+PgUp and Shift+PgDn scroll back through them, the title says how
far, and any key brings it back down. Over a program that draws its own
window, such as Azima, the wheel is Up and Down.
Ctrl+C stops the program running in the focused window. `Shutdown;` turns the
machine off, `Reboot;` restarts it.


## Sending programs to a running Z

Z reads its serial port as the keyboard of the window in front, and a
function or variable defined again replaces the old one. `tools/zsend.py`
uses that to send `.zc` files to a Z that is already running: change a
program, send it, run it again. No image to rebuild, no reboot. Only changes
to the kernel (the C files) still need a new image.

In QEMU:

    make live                     # Z, with its serial port on build/serial.sock
    make send F=sys/lila.zc       # from another shell; then Lila; in Z

Between two VMware machines, a virtual serial cable joins them. In the
settings of each machine add a Serial Port, "Use named pipe", the same name
on both (for example `\\.\pipe\z`); on Z choose "This end is the server", on
the Linux machine "This end is the client", and on both "The other end is a
virtual machine". Then, on the Linux machine (in the group `dialout`):

    tools/zsend.py /dev/ttyS0 sys/lila.zc
    tools/zsend.py /dev/ttyS0 -e 'Lila;'
    tools/zsend.py /dev/ttyS0 --get hello hello.zc   # a file made with Edit
    tools/zsend.py /dev/ttyS0 --put hello hello.zc   # and back, after a reboot
    tools/zsend.py /dev/ttyS0 --keep ~/zfiles        # keep what Bouderbala carries

A terminal must be the window in front in Z. Lines go one at a time, each
waiting for the prompt, and sending stops at the first error with the
message Z gave.

## Files from outside

The second serial port of Z (COM2) carries files, not keys. Bouderbala
takes in what comes there, a part of 8 KiB at a time, each checked with
its fingerprint and asked again if it arrived damaged, and the file lands
on the desktop: 8 MiB at most, a name of 31 letters (accents and spaces
become `_`).

From Windows, without administrator rights: in the settings of the
virtual machine of Z, Add, Serial Port, "Use named pipe", `\\.\pipe\zwin`,
"This end is the server", "The other end is an application", "Connect at
power on". Copy `tools/windows/` to Windows and run once

    powershell -ExecutionPolicy Bypass -File install.ps1

It puts `z-send.ps1` in `%LOCALAPPDATA%\Z`, "Z (VMware)" in the Send to menu
of the Explorer, and "Send to Z" on the desktop to drop files on; all in
your own profile. `uninstall.ps1` takes them away.

Where the administrator of the machine forbids scripts, give the pipe to
the Linux machine instead: on it, a second serial port with the same pipe,
"This end is the client", "The other end is a virtual machine" (and on Z,
"The other end is a virtual machine"). Then, on Linux:

    tools/zput.py /dev/ttyS1 notes.pdf lettre.txt

In QEMU, `make live` puts COM2 on `build/serial2.sock`, and
`make put F=notes.pdf` sends a file there.
## Windows

| Action | How |
|---|---|
| Help on the program in front | F1 |
| New terminal | F2, or `Term;` |
| Run something in a new window | `Spawn("Bounce;");` |
| Next window | F3, or click a window |
| Close a window | F4, its `x`, or `Exit;` |
| Move, resize | Drag the title bar; drag the bottom right corner |

In QEMU, click once so that it takes the mouse. Ctrl+Alt+G gives it back,
Ctrl+Alt+F leaves full screen, Ctrl+Alt+Q quits.

How it works:

- A task is a stack and a saved stack pointer. A task runs until it waits
  for a key, sleeps, or reaches the top of a loop after its 10 ms are up:
  the compiler puts a check there, so no interrupt ever switches tasks.
- All tasks share one address space and one table of compiled functions:
  what is defined in one terminal can be called from another.
- A window keeps no picture of itself. The window manager is a task that
  builds every frame from nothing, 30 times a second, when something
  changed: for each window, back to front, it draws the grid of characters,
  then the window's layer (what the program drew with `Plot`, `Line` and
  the others; it stays until `Cls`), then calls the program's draw function
  if it gave one with `DrawIt`. The finished frame is copied to the display.
- A draw function that fails, or takes more than 100 ms, is dropped; the
  window manager carries on.

## Layout

| Path | What it is |
|---|---|
| `boot/boot.asm` | Boot sector: loads stage 2 and the kernel from disk |
| `boot/stage2.asm` | Memory map, font, video mode, page tables, switch to long mode |
| `kernel/entry.asm` | Kernel entry; embeds the ZC programs of `sys/` |
| `kernel/hw.c` | Interrupts, timer, keyboard, mouse, serial ports, PC speaker |
| `kernel/pdf.c` | The text of PDF files: objects, inflate, fonts, pages |
| `kernel/gfx.c` | Drawing into a frame: pixels, lines, circles, characters |
| `kernel/task.c` | Tasks, switching between them, and each window's text |
| `kernel/win.c` | The window manager |
| `kernel/heap.c` | Memory allocator |
| `kernel/zc.c` | The ZC compiler (source text to x86-64 machine code, one pass) |
| `kernel/shell.c` | The terminals, and the functions ZC code can call |
| `kernel/math.c` | Sines, square roots and angles in whole numbers |
| `kernel/tex.c` | Textures stretched over walls and floors |
| `sys/*.zc` | Programs written in ZC, compiled when Z starts; `boot.zc` comes last |
| `tools/zsend.py` | Sends `.zc` files to a running Z over its serial port |
| `tools/zput.py` | Puts files on the desktop of a running Z, over its second serial port |
| `tools/windows/` | The same from Windows: `z-send.ps1`, and `install.ps1` for the Send to menu |
| `tests/` | The compiler and the PDF reader as Linux programs (`make test`), and the boot test |
| `tools/vscode-zc/` | Syntax colouring and snippets for `.zc` files in VS Code; see its README |
| `tools/mkiso.py` | Wraps the boot image in a CD image |

## Memory map

| Address | Contents |
|---|---|
| `0x0500` | 8x8 font copied from the video ROM, 256 glyphs (code page 437) |
| `0x1000`-`0x6FFF` | Page tables: first 4 GiB mapped one-to-one |
| `0x7000` | BIOS memory map |
| `0x7400` | Information on the video mode that was set |
| `0x7C00`, `0x7E00` | Boot sector, stage 2 |
| `0x10000` | Kernel (up to 512 KiB) |
| up to `0x200000` | Stack of the first task, growing down |
| `0x200000` and up | Heap: the other stacks, frames, compiled code |

## The ZC language

A C-like language in the spirit of HolyC.

- Types: `I64`, `U8`, `U0`, pointers to them, and one-dimensional arrays.
- Statements outside a function run immediately; variables declared there are global.
- A statement that starts with a string is a call to `Print`: `"x=%d\n", x;`
- A function that takes no arguments can be called without parentheses: `Cls;`
- `if` `else` `while` `for` `break` `continue` `return`, and the C operators
  except `?:`, the comma operator, casts and `sizeof`.
- At most 6 arguments per call. A function must be defined before it is used.
- `&Function` is the address of a function, as a number.
- No structs, no floating point, no preprocessor.

Drawing functions take coordinates in pixels from the top left of the
window, and colours from 0 to 15:

| Function | What it does |
|---|---|
| `Plot(x, y, c)` `Line(x0, y0, x1, y1, c)` | A pixel, a line |
| `Rect(x, y, w, h, c)` `Circle(x, y, r, c)` | Filled shapes |
| `Text(x, y, "text", c)` | Text at any position |
| `Pen(c)` `Tri(x0, y0, x1, y1, x2, y2)` | A filled triangle, in the colour of the pen |
| `RGB(r, g, b)` | A colour from 216, each part 0 to 5, beside the usual 0 to 15 |
| `Sin(a)` `Cos(a)` `ATan2(y, x)` `Sqrt(n)` | Whole numbers: angles in 1/100 degree, sines times 65536 |
| `Key(code)` | Is the key with this scan code held down? |
| `TexNew(w, h)` `TexInto(t)` `TexFree(t)` | A texture; draw into it, then `TexInto(0)`. Colour 255 leaves a hole |
| `Strip(t, u, x, y, height, width)` `Shade(n)` | Column `u` of a texture, stretched; `Shade` darkens, 0 to 3 |
| `Floor(t, p, horizon)` | A textured floor in perspective; `p` is described in `kernel/tex.c` |
| `Cell(col, row, ch, attr)` | Writes one character of the window's text grid directly (attr = fg + 16 * bg) |
| `Cols`, `Rows` | The size of the window's text grid |
| `Cursor(col, row)` | Shows the text cursor there; a negative column hides it |
| `Eval(src)` | Compiles and runs a text; 0, or -1 and `ErrMsg` gives the message |
| `Source` | The sources of `sys/`, as Z was built with them |
| `Daemon(name, &F, colour)` | Runs `U0 F()` in a task without a window; its lozenge goes in the top bar. Returns its slot |
| `Why(slot)` | Why a daemon ended (its error), or 0 |
| `Say(text)` | Shows the text in the top bar, in the daemon's colour, and keeps it in the diwan |
| `Said(i)`, `SaidColour(i)` | The i-th latest thing said, 0 for the latest |
| `Layer(where, &F)` | Calls `U0 F(w, h)` every frame: 0 on the desktop, 1 over everything (a veil that eats input); `&F` 0 removes it |
| `Idle` | Milliseconds since the last key, mouse move or serial input |
| `Jitter` | The clock cycle counter at each of those, stirred together |
| `HeapCheck` | The number of heap blocks, or minus the address of the first broken one |
| `Clock` | The battery clock: seconds since midnight |
| `Hash(p, n)` | FNV-1a of n bytes |
| `KText(0)`, `KText(1)` | Where the kernel's code and constants begin and end |
| `TaskWin(i)`, `TaskDaemon(i)`, `TaskProg(i)` | Whether task i has a window, is a daemon, and what it runs |
| `StrPrint(buf, size, fmt, ...)` | Formats into buf, like a string statement prints |
| `DiskCount`, `DiskSize(d)`, `DiskModel(d)`, `DiskPlace(d)` | The hard disks: how many, their size in sectors of 512 bytes, name, and where they sit |
| `DiskRead(d, lba, buf, n)`, `DiskWrite(d, lba, buf, n)` | n sectors from sector lba; 0, or -1 if the disk refused |
| `WinW` `WinH` | Size of the window |
| `MsX` `MsY` `MsB` | The mouse, and its buttons (1 left, 2 right, 4 middle) |
| `Cls` | Erase the text and the drawing |
| `DrawIt(&F)` | Call `U0 F(I64 w, I64 h)` for every frame; `DrawIt(0)` stops |

`Help;` lists every function.

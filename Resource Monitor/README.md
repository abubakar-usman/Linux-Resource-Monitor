# SysMon — Linux System Resource Monitor

Operating Systems PBL project. SysMon is a terminal program written in **C** that reads live
system information straight from the Linux kernel's **`/proc`** file system and shows it as a
dashboard, like `top`/`htop`. It doesn't call any of those tools or use any monitoring library:
every number is parsed and calculated by our own code.

Example screen (two-column layout on a wide terminal):

```
 SysMon 1.0 | ubuntu-vm | 14:02:11 | up 01:12:40 | Linux 6.8.0-49-generic x86_64 | every 1.0s
CPU [|||||||||||||||||||                         ]  42.5%  Mem  [||||||||||||        ] 1.21G/3.83G
    usr 38.0% sys 4.0% irq 0.5% iow 0.0% st 0.0%          Swp  [                    ] 0B/2.00G
  0 [||||||||||||   ]  80.2%   1 [|        ]   4.9%       /       [||||||||          ] 9.8G/24.5G
Load 0.92 0.41 0.20   Uptime 01:12:40                     IO  sda      R 0B/s   W 12.0K/s busy 0%
Tasks 212 (431 thr): 2 R  209 S  0 D  0 T  1 Z            Net enp0s3   RX 1.2K/s   TX 300B/s
Ctx sw/s 1843    Intr/s 905    Forks/s 0.4
    PID USER      S  PR  NI THR   VIRT    RES  CPU%  MEM%     TIME+  COMMAND
   2412 mahd      R  20   0   1  2.65M   312K  80.1   0.0   0:24.10  ./tools/cpuhog 1 60
   ...
```

## Features

| Area | What it shows / does | Where the data comes from |
|---|---|---|
| CPU | Total and per-core usage, split into user / kernel / irq / iowait / steal | `/proc/stat` |
| Kernel activity | Context switches/s, interrupts/s, new processes/s | `/proc/stat` |
| Memory | Used, reclaimable cache, swap | `/proc/meminfo` |
| Load & uptime | 1/5/15-minute load average, uptime, host, kernel | `/proc/loadavg`, `/proc/uptime`, `uname()` |
| Disk space | Used/total per file system | `/proc/mounts` + `statvfs()` |
| Disk I/O | Read/write speed and % busy per disk | `/proc/diskstats` |
| Network | Receive/transmit speed per interface | `/proc/net/dev` |
| Processes | PID, user, state, priority, nice, threads, VIRT, RES, CPU%, MEM%, CPU time, command | `/proc/<pid>/stat`, `status`, `cmdline` |
| Task states | Counts of running / sleeping / disk-wait / stopped / **zombie** | `/proc/<pid>/stat` |
| Process details | Memory breakdown, voluntary vs involuntary context switches, open files, scheduler policy, exe, cwd | `/proc/<pid>/status`, `fd/`, `exe`, `sched_getscheduler()` |
| Process control | Terminate, force kill, pause, resume, change nice (all threads) | `kill()`, `setpriority()` |
| Alerts | CPU/memory over a limit for 3 samples in a row, disk nearly full | — |
| Logging | One CSV row per sample, for graphs in the report | — |
| Other modes | `--once` snapshot report, `--batch` one line per interval | — |

## Project structure

```
Resource Monitor/
├── Makefile
├── README.md
├── docs/VIVA_NOTES.md     OS concepts behind every feature + likely viva questions
├── src/
│   ├── main.c             command-line options, picks the mode
│   ├── monitor.c/.h       calls every collector once per sample, keeps session stats
│   ├── cpu.c/.h           /proc/stat     -> CPU %, context switches, interrupts
│   ├── mem.c/.h           /proc/meminfo  -> memory and swap
│   ├── system.c/.h        /proc/loadavg, /proc/uptime, uname()
│   ├── disk.c/.h          /proc/mounts + statvfs(), /proc/diskstats
│   ├── net.c/.h           /proc/net/dev
│   ├── proc.c/.h          /proc/<pid>/... -> process table and details
│   ├── control.c/.h       kill() and setpriority()
│   ├── alert.c/.h         threshold alerts
│   ├── logger.c/.h        CSV logging
│   ├── report.c/.h        --once and --batch text output
│   ├── ui.c/.h            ncurses dashboard and keyboard handling
│   └── util.c/.h          open()/read() file helper, formatting
└── tools/                 small C programs for the live demo
    ├── cpuhog.c           busy-loop worker processes (fork)
    ├── memhog.c           allocates and touches memory step by step
    └── zombie.c           creates zombie children on purpose
```

## 1. Get the folder into the VM

Choose one way:

**VirtualBox shared folder (easiest).** VM → *Settings → Shared Folders* → add `OS PBL`,
tick *Auto-mount*. Inside Ubuntu or Kali:

```bash
sudo usermod -aG vboxsf $USER      # once, then log out and back in (or reboot)
cp -r "/media/sf_OS_PBL/Resource Monitor" ~/sysmon
cd ~/sysmon
```

(Guest Additions must be installed. On Kali: `sudo apt install -y virtualbox-guest-x11`.)

**VMware shared folder.** *VM → Settings → Options → Shared Folders*, then the folder is at
`/mnt/hgfs/OS PBL/`. Copy it the same way.

**No shared folder?** Zip `Resource Monitor`, put it on GitHub/Google Drive/USB and download it
inside the VM.

Copying the folder to your home directory (`~/sysmon`) instead of building inside the shared
folder avoids permission problems.

## 2. Install the compiler and ncurses (once per VM)

Same command on **Ubuntu** and **Kali**:

```bash
sudo apt update
sudo apt install -y build-essential libncurses-dev
```

## 3. Build and run

If the folder has `Makefile.txt` instead of `Makefile` (Windows copy), rename it first:
`mv Makefile.txt Makefile`. The copy inside `Resource Monitor.zip` already has the right name.

```bash
make                 # builds ./sysmon and the demo tools in tools/
./sysmon             # live dashboard
sudo ./sysmon        # needed to kill/renice other users' processes or lower nice
```

Other modes:

```bash
./sysmon --once                  # one detailed snapshot (good for the report)
./sysmon -b -n 10                # 10 one-line samples, vmstat-style
./sysmon -d 2 -l session.csv     # refresh every 2 s and log every sample
./sysmon --cpu-alert 75          # alert when CPU stays >= 75%
./sysmon --help
```

## Keyboard

| Key | Action |
|---|---|
| ↑ ↓ PgUp PgDn Home End | Move the selection |
| `s` / `r` | Next sort column / reverse order |
| `P` `M` `T` `N` | Sort by CPU, memory, CPU time, PID |
| `/` | Filter by name, user or PID (`Esc` clears) |
| `Enter` or `i` | Details window for the selected process |
| `k` | **SIGTERM**: ask the process to exit (asks y/N) |
| `K` | **SIGKILL**: force kill (asks y/N) |
| `p` / `c` | **SIGSTOP** pause / **SIGCONT** resume |
| `n` | Change nice value (−20 … 19) |
| `H` | Hide/show kernel threads |
| `l` | Start/stop CSV logging (`sysmon_log.csv`) |
| `+` / `−` | Slower / faster refresh |
| `Space` | Freeze the screen (for screenshots) |
| `h` | Help |
| `q` | Quit (prints a session summary) |

Colours: CPU bars are **green** for user, **red** for kernel, **yellow** for irq/steal and
**cyan** for iowait. In the memory bar, the coloured part is used memory and **yellow** is
cache the kernel can free. Process states: **R** green, **Z** red, **T** yellow, **D** magenta.
Kernel threads are blue.

## Demo script (presentation)

Open two terminals: SysMon in one, the commands below in the other.

1. **CPU load and per-core bars.** Run `./tools/cpuhog 1 60`. One core goes to ~100% and
   `cpuhog` jumps to the top of the table. After 3 seconds above 90%, the red CPU alert appears.

2. **Scheduling priority (nice).** Run `taskset -c 0 ./tools/cpuhog 2 90`. Both workers are
   pinned to core 0, so each gets about 50%. Select one, press `n`, type `19`. Its share
   drops to a few percent and the other worker gets the rest. That's the CFS scheduler
   weighting by nice value.

3. **Process states and signals.** Select a worker and press `p`. Its state becomes **T**
   (stopped) and its CPU goes to 0. Press `c` and it goes back to **R**. Press `k` then `y`
   to terminate it.

4. **Zombies.** Run `./tools/zombie 3 60`. Three red `<defunct>` processes appear and the task
   line shows `3 Z`. Pressing `K` on a zombie does nothing because it's already dead. Kill the
   **parent** (`zombie` with state S) instead, and init adopts and reaps the children.

5. **Memory.** Run `./tools/memhog 1024 30` (use about half your VM's RAM). The memory bar
   grows step by step. Press `Enter` on `memhog` to see **virtual** and **resident** memory
   grow together, because every page is written to.

6. **Disk I/O.** Run
   `dd if=/dev/zero of=~/test.img bs=1M count=1024 oflag=direct && rm ~/test.img`
   and watch the disk's write speed and busy %.

7. **Network.** Run `sudo apt update` (or download any large file) and watch RX on `enp0s3`
   or `eth0`.

8. **Logging for the report.** Press `l`, run the demos, then press `l` again. Open
   `sysmon_log.csv` in Excel or Google Sheets and plot `cpu_pct` and `mem_pct` against time.

## Checking accuracy

Run these next to SysMon. The numbers should match closely (they're sampled at slightly
different moments):

| SysMon | Compare with |
|---|---|
| CPU %, per-process CPU % | `top` (press `1` for per core) |
| Memory used / available | `free -h` |
| File systems | `df -h` |
| Load average, uptime | `uptime` |
| Process count, states | `ps -eo pid,stat,ni,nlwp,rss,comm` |
| Disk / network speed | `vmstat 1`, `cat /proc/net/dev` |

To show the system calls SysMon makes, run `strace -c ./sysmon --once`.

## Troubleshooting

| Problem | Fix |
|---|---|
| `ncurses.h: No such file or directory` | `sudo apt install libncurses-dev` |
| `make: command not found` / `gcc` missing | `sudo apt install build-essential` |
| "Terminal too small" | Make the window at least 60×16 (bigger is better) |
| No colours / strange characters | `export TERM=xterm-256color` |
| "Operation not permitted" on kill / renice | It's another user's process: run `sudo ./sysmon` |
| Only one core bar | Give the VM 2+ CPUs (VM settings → System → Processor) |
| Shared folder not visible | Install Guest Additions and add yourself to `vboxsf` (step 1) |

## Tested

Built with `-Wall -Wextra` and no warnings (GCC 13, Ubuntu 24.04). Checked against `top`,
`free`, `df` and `ps` under CPU, memory and zombie load. `valgrind` reported no memory errors
or leaks in SysMon's own code. Kill/renice permission errors were tested as a normal user.

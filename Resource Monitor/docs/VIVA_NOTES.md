# SysMon — OS concepts and viva notes

This file explains the operating-system idea behind each part of SysMon, where it is in the
code, and answers to questions an examiner is likely to ask.

---

## 1. The `/proc` file system

`/proc` is a **virtual file system** (procfs). The files don't exist on disk: when a program
calls `read()` on `/proc/stat`, the kernel produces the text at that moment from its internal
data structures. It's the kernel's official interface for exposing process and system
information to user space, and `top`, `ps`, `free` and `htop` all read it.

SysMon reads it with the raw system calls `open()`, `read()` and `close()` (`util.c →
read_file()`), not with stdio, so you can see exactly how the program talks to the kernel.

| File | Used for | Code |
|---|---|---|
| `/proc/stat` | CPU ticks per mode, context switches, interrupts, forks | `cpu.c` |
| `/proc/meminfo` | Memory and swap | `mem.c` |
| `/proc/loadavg`, `/proc/uptime` | Load average, uptime | `system.c` |
| `/proc/mounts` | Mounted file systems | `disk.c` |
| `/proc/diskstats` | Sectors read/written, busy time per disk | `disk.c` |
| `/proc/net/dev` | Bytes in/out per network interface | `net.c` |
| `/proc/<pid>/stat` | State, parent, CPU ticks, priority, nice, threads, memory | `proc.c` |
| `/proc/<pid>/status` | UID, VmRSS/VmSize, context switches | `proc.c` |
| `/proc/<pid>/cmdline` | Full command line (argv separated by `\0`) | `proc.c` |
| `/proc/<pid>/fd/`, `exe`, `cwd`, `task/` | Open files, executable, working dir, threads | `proc.c`, `control.c` |

## 2. System calls SysMon uses

| System call | Purpose |
|---|---|
| `open`, `read`, `close` | Read `/proc` files |
| `getdents64` (via `opendir`/`readdir`) | List `/proc` to find every PID |
| `statvfs` | Size / free blocks of a file system |
| `uname` | Host name, kernel release, architecture |
| `kill` | Send signals: SIGTERM, SIGKILL, SIGSTOP, SIGCONT |
| `setpriority` | Change nice value |
| `sched_getscheduler` | Scheduling policy of a process |
| `readlink` | Read `/proc/<pid>/exe` and `cwd` symbolic links |
| `sigaction` | Handle Ctrl+C so the terminal is restored cleanly |
| `clock_gettime`, `nanosleep` | Measure intervals, sleep between samples |
| `fork`, `_exit` (demo tools) | Create processes / zombies |

**Live proof:** `strace -c ./sysmon --once` counts every system call the program makes.

## 3. CPU usage

The kernel counts time in **clock ticks (jiffies)**, usually 100 per second
(`sysconf(_SC_CLK_TCK)`). For every CPU, `/proc/stat` holds how many ticks were spent in
each mode **since boot**:

```
cpu  user nice system idle iowait irq softirq steal
```

A single reading can't tell you about "now", so SysMon reads it twice and uses the
difference:

```
busy%  = 100 × (Δtotal − Δidle − Δiowait) / Δtotal
user%  = 100 × (Δuser + Δnice) / Δtotal          (your programs)
sys%   = 100 × Δsystem / Δtotal                   (kernel, e.g. system calls)
```

- **iowait** counts as idle: the CPU had nothing to run while waiting for the disk.
- **steal** is time the hypervisor (VirtualBox/VMware) gave to another VM. You'll see it
  in a VM when the host is busy.
- `counter_delta()` returns 0 if a counter goes backwards, which some kernels do for
  iowait.

**Per-process CPU%** works the same way with the process's own `utime + stime`:

```
cpu% = Δ(utime + stime) / (elapsed seconds × CLK_TCK) × 100
```

100% means one full core (the same convention as `top`), so a multi-threaded program can
show more than 100%.

## 4. Memory

- **MemTotal**: RAM the kernel can use.
- **MemFree**: RAM nobody is using at all. It's usually small, because Linux uses spare RAM
  as cache.
- **MemAvailable**: the kernel's estimate of how much can be given to new programs without
  swapping. It includes cache that can be dropped.
- SysMon (and modern `free`) define **used = MemTotal − MemAvailable**.
- The yellow part of the memory bar is cache the kernel can free (`MemAvailable − MemFree`).

**VIRT vs RES:**
- **VIRT (virtual size)** is all the address space the process has *reserved*: code,
  libraries, heap, mapped files, memory that was `malloc()`ed but never touched.
- **RES (resident set size)** is the pages actually in physical RAM right now.
- `tools/memhog.c` shows the difference. `malloc()` only reserves virtual memory, and a
  page becomes resident on the first write (demand paging). That's why the tool calls
  `memset()`.

**MEM% = RSS pages × page size / MemTotal.**

## 5. Processes and their states

| State | Meaning |
|---|---|
| **R** | Running or ready on a run queue |
| **S** | Interruptible sleep (waiting for an event, e.g. keyboard, network, timer) |
| **D** | Uninterruptible sleep (usually waiting on disk I/O; even SIGKILL waits) |
| **T** | Stopped by SIGSTOP / Ctrl+Z |
| **Z** | Zombie: has exited, but the parent hasn't collected its exit status with `wait()` |
| **I** | Idle kernel thread |

**Zombie:** after `exit()`, the kernel frees the process's memory but keeps its PID and exit
status until the parent calls `wait()`. Killing a zombie does nothing because it's already
dead. To remove it, kill (or fix) the **parent**. The orphaned zombie is then **adopted by
init (PID 1)**, which calls `wait()` and reaps it.

**Orphan:** a living process whose parent died. It's re-parented to init (or a subreaper).

**Kernel threads:** have no user-space memory and no command line. SysMon detects them with the
`PF_KTHREAD` flag (0x00200000) in field 9 of `/proc/<pid>/stat` and shows them as
`[name]` in blue.

**PID reuse:** PIDs get recycled. SysMon only compares CPU time with the previous sample
if both the PID **and the start time** (field 22) match, so a new process with an old PID
doesn't get a wrong CPU%.

## 6. Signals

| Signal | Key | Can the process catch/ignore it? | Effect |
|---|---|---|---|
| SIGTERM (15) | `k` | Yes | Polite request to exit; the program can clean up first |
| SIGKILL (9) | `K` | **No** | The kernel removes the process immediately |
| SIGSTOP (19) | `p` | **No** | Pauses the process (state T) |
| SIGCONT (18) | `c` | Yes (handler), but it always resumes | Continues a stopped process |

SIGKILL and SIGSTOP can't be caught, so the OS always keeps control over every process.
Normal users can only signal **their own** processes; root can signal any process.
`kill()` returns `EPERM` otherwise, and SysMon shows that message.

## 7. Scheduling, priority and nice

- Linux's normal scheduler is **CFS** (since 6.6, **EEVDF**, which also works with weights).
  Every runnable task gets CPU time in proportion to its **weight**, and the weight comes
  from the **nice** value (−20 … 19).
- Each nice step changes the weight by about 1.25×. Nice 0 has weight 1024 and nice 19 has
  weight 15.
- **Demo result:** two busy processes on one core get 50% / 50%. After `renice 19` on one
  of them: about 97% / 1.4%, as the weights predict (15 / (1024 + 15) ≈ 1.4%). See
  README demo 2.
- The **PR** column = 20 + nice for normal processes. Real-time tasks (SCHED_FIFO/RR) show
  negative values or `rt`.
- **Anyone can raise their own nice (lower priority). Only root can lower it**, which needs
  the `CAP_SYS_NICE` capability (`EACCES`). Otherwise any user could starve the system.
- On Linux, nice belongs to each **thread**. `setpriority(PRIO_PROCESS, pid, …)` only
  changes the thread with that ID, so `control.c` walks `/proc/<pid>/task/` and renices
  every thread.

## 8. Context switches and interrupts

- **Context switch:** the CPU stops one task and starts another, saving and restoring
  registers. `/proc/stat` → `ctxt` counts them for the whole system.
- Per process (details window):
  - **voluntary**: the process gave up the CPU itself (it blocked on I/O, slept, or waited
    on a lock).
  - **involuntary**: the scheduler **pre-empted** it because its time slice ended or a
    higher-priority task woke up.
  - A CPU-bound program (cpuhog) shows mostly involuntary switches. An interactive or I/O
    program shows mostly voluntary ones.
- **Interrupts:** hardware tells the CPU something happened (timer, disk, network). The
  first number on the `intr` line is the total.

## 9. Load average vs CPU%

**Load average** is the exponentially averaged number of tasks that are **runnable (R) or in
uninterruptible sleep (D)** over 1, 5 and 15 minutes. CPU% is how busy the cores were in
the last interval.

On a 2-core VM, load 2.0 means fully used. A load above the number of cores means tasks are
waiting. Load can be high while CPU% is low when many tasks are stuck in D (disk wait).

## 10. Disk and network

- `statvfs()` returns block counts. used = (blocks − free) × fragment size.
  `Use% = used / (used + available to normal users)`, the same as `df`. ext4 reserves about
  5% for root, which is why `used + avail < total`.
- `/proc/diskstats` counts **512-byte sectors**, whatever the real sector size.
  Speed = Δsectors × 512 / seconds. **Busy %** = Δ(ms doing I/O) / elapsed ms.
- Partitions (sda1) are skipped and whole disks are found via `/sys/block/<name>`. LVM
  `dm-*` devices are left out of totals so the same I/O isn't counted twice.
- `/proc/net/dev` has bytes received/sent since boot. Speed = Δbytes / seconds. Loopback
  (`lo`) is left out of totals.

## 11. Design decisions (why we did it this way)

| Decision | Reason |
|---|---|
| **C** | The language of the Linux kernel and of system calls. We used it in the OS labs. |
| Read `/proc` directly, no `libprocps`/`psutil` | Shows that we understand the kernel interface. Every number is calculated by our code. |
| **ncurses** text UI | Runs in any terminal, over SSH and in both VMs. Light enough that the monitor barely uses the resources it measures. |
| Two readings + delta | Kernel counters are cumulative since boot. |
| Modules (`cpu.c`, `mem.c`, …) | Each `/proc` source has its own small file. Easy to test and explain. |
| Cache user name and command line per PID | Fewer `/proc` reads each second. Refreshed when the PID's start time or name changes (after `exec()`). |
| Alerts need 3 samples in a row | A one-second spike isn't a problem. Sustained load is. |
| `fflush()` after every log row | The CSV survives even if the program is killed. |
| Ask y/N before SIGTERM/SIGKILL | Avoids killing something by accident. PID 1 and SysMon itself are protected. |

## 12. Likely viva questions

1. **Where does SysMon get its data?** From `/proc`, a virtual file system the kernel
   generates on every read, plus a few system calls (`statvfs`, `uname`). It doesn't run
   `top` or `ps`.
2. **How do you calculate CPU usage?** Read `/proc/stat` twice and compare the tick
   counters: busy = 1 − Δ(idle + iowait) / Δtotal.
3. **Why do you need two readings?** The counters are totals since boot. Only the
   difference describes the last interval.
4. **What is a jiffy / CLK_TCK?** One timer tick, usually 1/100 s, and the unit of CPU time
   in `/proc`.
5. **Difference between MemFree and MemAvailable?** Free is completely unused memory.
   Available also counts cache the kernel can drop, so it's the realistic number.
6. **What is a zombie and how do you remove it?** An exited process whose parent hasn't
   called `wait()`. Kill or fix the parent, and init adopts and reaps it.
7. **SIGTERM vs SIGKILL?** TERM can be caught so the program can clean up. KILL can't be
   caught and the kernel removes the process immediately.
8. **Why can't a normal user lower nice?** It needs `CAP_SYS_NICE`. Otherwise users could
   take CPU away from everyone else.
9. **What does nice actually change?** The task's weight in the CFS/EEVDF scheduler, which
   is its share of CPU when tasks compete (the 50/50 → 97/1.4 demo).
10. **VIRT vs RES?** Reserved address space vs pages really in RAM. Pages become resident on
    first use (demand paging).
11. **Voluntary vs involuntary context switch?** The task blocked by itself vs it was
    pre-empted by the scheduler.
12. **What is load average?** The average number of runnable + uninterruptible tasks over 1,
    5 and 15 minutes.
13. **How do you know a process is a kernel thread?** The PF_KTHREAD flag in
    `/proc/<pid>/stat`. Also, it has no command line.
14. **What happens if a PID is reused between samples?** The start time differs, so it's
    treated as a new process.
15. **How did you verify the results?** Compared with `top`, `free`, `df` and `ps` under
    load from our own cpuhog/memhog/zombie tools, and checked memory safety with valgrind.

## 13. Limitations / future work

- Per-process disk I/O (`/proc/<pid>/io`) needs root for other users' processes.
- No GPU or temperature data. Could add `/sys/class/thermal/` or `/sys/class/hwmon/`.
- History graphs inside the UI (currently the CSV log is used for graphs).
- A tree view by parent PID (ppid is already collected).
- cgroup / container resource limits (`/sys/fs/cgroup/`).

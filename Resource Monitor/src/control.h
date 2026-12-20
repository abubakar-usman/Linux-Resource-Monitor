/*
 * control.h - acting on processes with system calls
 *
 *   kill(pid, sig)                 send a signal (SIGTERM, SIGKILL, SIGSTOP...)
 *   setpriority(PRIO_PROCESS, ...) change the nice value
 *
 * You can only signal / renice your own processes unless you are root.
 * Lowering nice (raising priority) always needs root (CAP_SYS_NICE).
 */
#ifndef CONTROL_H
#define CONTROL_H

#include <stddef.h>

int proc_send_signal(int pid, int sig, char *msg, size_t n);
int proc_set_nice(int pid, int nice_value, char *msg, size_t n);
const char *signal_label(int sig);

#endif

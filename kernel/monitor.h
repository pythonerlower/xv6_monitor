#ifndef XV6_MONITOR_H
#define XV6_MONITOR_H

#include "types.h"
#include "param.h"

#define MON_MAX_PROCS NPROC
#define MON_MAX_SYSCALLS 64
#define MON_PROC_NAME_LEN 16

struct mon_proc_entry {
  int pid;
  int state;
  char name[MON_PROC_NAME_LEN];
  uint64 pages;
  int mmaps;
  uint64 read_calls;
  uint64 write_calls;
};

struct mon_snapshot {
  uint64 total_ticks;
  uint64 user_ticks;
  uint64 kernel_ticks;
  uint64 idle_ticks;

  uint64 page_faults;

  uint64 mem_total;
  uint64 mem_used;
  uint64 mem_free;

  uint64 disk_read_reqs;
  uint64 disk_write_reqs;
  uint64 uart_intrs;

  uint64 bcache_requests;
  uint64 bcache_hits;
  uint64 bcache_misses;
  uint64 log_commits;
  uint64 inode_locks_held;
  uint64 active_files;

  uint64 syscall_counts[MON_MAX_SYSCALLS];

  int proc_count;
  struct mon_proc_entry procs[MON_MAX_PROCS];
};

#endif

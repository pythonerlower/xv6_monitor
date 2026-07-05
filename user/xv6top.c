#include "kernel/types.h"
#include "kernel/stat.h"
#include "kernel/syscall.h"
#include "kernel/fs.h"
#include "kernel/monitor.h"
#include "user/user.h"

#define BAR_W 20
#define TOPN 3
#define DEFAULT_SAMPLES 20

static char *state_name(int st)
{
  switch(st){
  case 0: return "UNUSED";
  case 1: return "SLEEP";
  case 2: return "RUNNBL";
  case 3: return "RUN   ";
  case 4: return "ZOMBIE";
  default: return "?";
  }
}

static void
print_spaces(int n)
{
  for(int i = 0; i < n; i++)
    printf(" ");
}

static int
digits_u64(uint64 x)
{
  int d = 1;
  while(x >= 10){
    x /= 10;
    d++;
  }
  return d;
}

static void
print_proc_row(struct mon_proc_entry *p)
{
  int n;
  printf("| %d", p->pid);
  n = 4 - digits_u64((uint64)p->pid);
  if(n > 0) print_spaces(n);

  printf(" %s", state_name(p->state));
  n = 7 - strlen(state_name(p->state));
  if(n > 0) print_spaces(n);

  printf(" %s", p->name);
  n = 16 - strlen(p->name);
  if(n > 0) print_spaces(n);

  printf(" %d", (int)p->pages);
  n = 5 - digits_u64((uint64)p->pages);
  if(n > 0) print_spaces(n);

  printf(" %d", p->mmaps);
  n = 5 - digits_u64((uint64)(p->mmaps < 0 ? 0 : p->mmaps));
  if(n > 0) print_spaces(n);

  printf(" %d/%d", (int)p->read_calls, (int)p->write_calls);
  n = 15 - (digits_u64(p->read_calls) + 1 + digits_u64(p->write_calls));
  if(n > 0) print_spaces(n);

  printf(" |\n");
}

static char *syscall_name(int n)
{
  switch(n){
  case SYS_fork: return "fork";
  case SYS_exit: return "exit";
  case SYS_wait: return "wait";
  case SYS_pipe: return "pipe";
  case SYS_read: return "read";
  case SYS_kill: return "kill";
  case SYS_exec: return "exec";
  case SYS_fstat: return "fstat";
  case SYS_chdir: return "chdir";
  case SYS_dup: return "dup";
  case SYS_getpid: return "getpid";
  case SYS_sbrk: return "sbrk";
  case SYS_sleep: return "sleep";
  case SYS_uptime: return "uptime";
  case SYS_open: return "open";
  case SYS_write: return "write";
  case SYS_mknod: return "mknod";
  case SYS_unlink: return "unlink";
  case SYS_link: return "link";
  case SYS_mkdir: return "mkdir";
  case SYS_close: return "close";
  case SYS_trace: return "trace";
  case SYS_sysinfo: return "sysinfo";
  case SYS_sigalarm: return "sigalarm";
  case SYS_sigreturn: return "sigreturn";
  case SYS_symlink: return "symlink";
  case SYS_mmap: return "mmap";
  case SYS_munmap: return "munmap";
  case SYS_monstat: return "monstat";
  default: return "sys";
  }
}

static void print_bar(int percent)
{
  int filled = percent * BAR_W / 100;
  if(filled < 0) filled = 0;
  if(filled > BAR_W) filled = BAR_W;
  for(int i = 0; i < BAR_W; i++)
    printf(i < filled ? "=" : " ");
}

static uint64
delta_u64(uint64 cur, uint64 prev)
{
  if(cur >= prev)
    return cur - prev;
  return 0;
}

static struct mon_snapshot prev_snap;
static struct mon_snapshot cur_snap;

int
main(int argc, char **argv)
{
  int samples = DEFAULT_SAMPLES;
  int loop_count = 0;

  if(argc >= 2){
    samples = atoi(argv[1]);
    if(samples < 0)
      samples = DEFAULT_SAMPLES;
  }

  if(monstat(&prev_snap) < 0){
    printf("xv6top: monstat unavailable\n");
    exit(1);
  }

  while(1){
    sleep(10);
    if(monstat(&cur_snap) < 0){
      printf("xv6top: monstat failed\n");
      exit(1);
    }

    uint64 dt = delta_u64(cur_snap.total_ticks, prev_snap.total_ticks);
    if(dt == 0)
      dt = 1;

    uint64 duser = delta_u64(cur_snap.user_ticks, prev_snap.user_ticks);
    uint64 dsys = delta_u64(cur_snap.kernel_ticks, prev_snap.kernel_ticks);
    uint64 didle = delta_u64(cur_snap.idle_ticks, prev_snap.idle_ticks);
    uint64 dbusy = duser + dsys;
    if(dbusy + didle > dt)
      dt = dbusy + didle;

    int busy_pct = (int)(dbusy * 100 / dt);
    int user_pct = (int)(duser * 100 / dt);
    int sys_pct = (int)(dsys * 100 / dt);

    uint64 pfps = delta_u64(cur_snap.page_faults, prev_snap.page_faults);
    uint64 dr = delta_u64(cur_snap.disk_read_reqs, prev_snap.disk_read_reqs);
    uint64 dw = delta_u64(cur_snap.disk_write_reqs, prev_snap.disk_write_reqs);
    uint64 dkbr = dr * BSIZE / 1024;
    uint64 dkbw = dw * BSIZE / 1024;
    uint64 duart = delta_u64(cur_snap.uart_intrs, prev_snap.uart_intrs);

    int mem_pct = 0;
    if(cur_snap.mem_total > 0)
      mem_pct = (int)(cur_snap.mem_used * 100 / cur_snap.mem_total);

    int hit_pct = 0;
    if(cur_snap.bcache_requests > 0)
      hit_pct = (int)(cur_snap.bcache_hits * 100 / cur_snap.bcache_requests);

    printf("\033[2J\033[H");
    printf("+-----------------------------------------------------------------+\n");
    printf("| XV6 SYSTEM MONITOR                              [Refresh: 1s]   |\n");
    printf("+-----------------------------------------------------------------+\n");
    printf("| [Process/CPU] CPU: [");
    print_bar(busy_pct);
    printf("] %d%% (Sys:%d%% User:%d%%) |\n", busy_pct, sys_pct, user_pct);

    printf("| [Memory]      RAM: [");
    print_bar(mem_pct);
    printf("] %d/%d KB | PF/s: %d                |\n",
           (int)(cur_snap.mem_used / 1024), (int)(cur_snap.mem_total / 1024), (int)pfps);
    printf("| [Device I/O]  Disk: %d KB/s (R:%d W:%d) | UART Int/s: %d        |\n",
           (int)(dkbr + dkbw), (int)dr, (int)dw, (int)duart);

    printf("| [File System] Cache Hit: %d%% (%d/%d) | InodeLocks:%d Files:%d   |\n",
           hit_pct,
           (int)cur_snap.bcache_hits,
           (int)cur_snap.bcache_requests,
           (int)cur_snap.inode_locks_held,
           (int)cur_snap.active_files);

    printf("+-----------------------------------------------------------------+\n");
    printf("| PID  STATE   NAME             PAGES MMAPS  READ/WRITE           |\n");

    int shown = cur_snap.proc_count;
    if(shown > 10)
      shown = 10;
    for(int i = 0; i < shown; i++){
      print_proc_row(&cur_snap.procs[i]);
    }

    printf("+-----------------------------------------------------------------+\n");

    int top_idx[TOPN] = {0, 0, 0};
    uint64 top_val[TOPN] = {0, 0, 0};
    for(int i = 1; i < MON_MAX_SYSCALLS; i++){
      if(i == SYS_monstat)
        continue;
      uint64 d = delta_u64(cur_snap.syscall_counts[i], prev_snap.syscall_counts[i]);
      for(int t = 0; t < TOPN; t++){
        if(d > top_val[t]){
          for(int m = TOPN - 1; m > t; m--){
            top_val[m] = top_val[m - 1];
            top_idx[m] = top_idx[m - 1];
          }
          top_val[t] = d;
          top_idx[t] = i;
          break;
        }
      }
    }

    printf("| [Interface] TOP SYSCALLS: ");
    for(int i = 0; i < TOPN; i++){
      if(i > 0)
        printf(" ");
      if(top_val[i] == 0)
        printf("-(0)");
      else
        printf("%s(%d)", syscall_name(top_idx[i]), (int)top_val[i]);
    }
    printf(" |\n");
    printf("+-----------------------------------------------------------------+\n");
    printf("| log commits: %d/s                                                |\n", (int)delta_u64(cur_snap.log_commits, prev_snap.log_commits));
    printf("+-----------------------------------------------------------------+\n");

    prev_snap = cur_snap;
    loop_count++;
    if(samples > 0 && loop_count >= samples)
      break;
  }

  printf("xv6top: done (%d samples)\n", loop_count);
  exit(0);
}

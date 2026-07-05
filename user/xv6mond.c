#include "kernel/types.h"
#include "kernel/stat.h"
#include "kernel/syscall.h"
#include "kernel/fs.h"
#include "kernel/monitor.h"
#include "user/user.h"

static struct mon_snapshot prev_snap;
static struct mon_snapshot cur_snap;

static uint64
u64_delta(uint64 cur, uint64 prev)
{
  if(cur >= prev)
    return cur - prev;
  return 0;
}

int
main(int argc, char **argv)
{
  int interval_ticks = 10; // 1 second
  int rounds = -1;

  for(int i = 1; i < argc; i++){
    if(argv[i][0] == '-' && argv[i][1] == 'i' && i + 1 < argc){
      interval_ticks = atoi(argv[++i]);
      if(interval_ticks < 1)
        interval_ticks = 1;
    } else if(argv[i][0] == '-' && argv[i][1] == 'n' && i + 1 < argc){
      rounds = atoi(argv[++i]);
    } else {
      printf("usage: xv6mond [-i ticks] [-n rounds]\n");
      exit(1);
    }
  }

  if(monstat(&prev_snap) < 0){
    printf("xv6mond: monstat unavailable\n");
    exit(1);
  }

  while(rounds != 0){
    sleep(interval_ticks);
    if(monstat(&cur_snap) < 0){
      printf("xv6mond: monstat failed\n");
      exit(1);
    }

    uint64 dt = u64_delta(cur_snap.total_ticks, prev_snap.total_ticks);
    if(dt == 0)
      dt = 1;

    uint64 duser = u64_delta(cur_snap.user_ticks, prev_snap.user_ticks);
    uint64 dsys = u64_delta(cur_snap.kernel_ticks, prev_snap.kernel_ticks);
    uint64 didle = u64_delta(cur_snap.idle_ticks, prev_snap.idle_ticks);
    uint64 dbusy = duser + dsys;
    if(dbusy + didle > dt)
      dt = dbusy + didle;

    int cpu_busy = (int)(dbusy * 100 / dt);
    int cpu_sys = (int)(dsys * 100 / dt);
    int cpu_user = (int)(duser * 100 / dt);

    int mem_used_kb = (int)(cur_snap.mem_used / 1024);
    int mem_total_kb = (int)(cur_snap.mem_total / 1024);

    int mem_pct = 0;
    if(cur_snap.mem_total > 0)
      mem_pct = (int)(cur_snap.mem_used * 100 / cur_snap.mem_total);

    uint64 pfps = u64_delta(cur_snap.page_faults, prev_snap.page_faults);
    uint64 dr = u64_delta(cur_snap.disk_read_reqs, prev_snap.disk_read_reqs);
    uint64 dw = u64_delta(cur_snap.disk_write_reqs, prev_snap.disk_write_reqs);
    uint64 disk_kbs = (dr + dw) * BSIZE / 1024;
    uint64 uart_ps = u64_delta(cur_snap.uart_intrs, prev_snap.uart_intrs);
    uint64 commits_ps = u64_delta(cur_snap.log_commits, prev_snap.log_commits);

    int cache_hit_pct = 0;
    if(cur_snap.bcache_requests > 0)
      cache_hit_pct = (int)(cur_snap.bcache_hits * 100 / cur_snap.bcache_requests);

    // Send monitor payload via APC control string so terminal does not render it.
    // Host bridge still extracts MON|... from the raw serial stream.
    printf("\033_MON|tick=%d|cpu_busy=%d|cpu_sys=%d|cpu_user=%d|mem_used_kb=%d|mem_total_kb=%d|mem_pct=%d|pf_s=%d|disk_kbs=%d|disk_r=%d|disk_w=%d|uart_s=%d|cache_hit_pct=%d|inode_locks=%d|files=%d|log_commits_s=%d|proc=%d\033\\",
           (int)cur_snap.total_ticks,
           cpu_busy,
           cpu_sys,
           cpu_user,
           mem_used_kb,
           mem_total_kb,
           mem_pct,
           (int)pfps,
           (int)disk_kbs,
           (int)dr,
           (int)dw,
           (int)uart_ps,
           cache_hit_pct,
           (int)cur_snap.inode_locks_held,
           (int)cur_snap.active_files,
           (int)commits_ps,
           cur_snap.proc_count);

    prev_snap = cur_snap;
    if(rounds > 0)
      rounds--;
  }

  exit(0);
}

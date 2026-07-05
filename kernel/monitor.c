#include "types.h"
#include "param.h"
#include "memlayout.h"
#include "riscv.h"
#include "spinlock.h"
#include "proc.h"
#include "defs.h"
#include "monitor.h"

extern struct proc proc[NPROC];
extern char end[];

static struct {
  uint64 total_ticks;
  uint64 user_ticks;
  uint64 kernel_ticks;
  uint64 idle_ticks;

  uint64 page_faults;

  uint64 disk_read_reqs;
  uint64 disk_write_reqs;
  uint64 uart_intrs;

  uint64 bcache_requests;
  uint64 bcache_hits;
  uint64 bcache_misses;

  uint64 log_commits;
  uint64 inode_locks_held;

  uint64 syscall_counts[MON_MAX_SYSCALLS];
} mon;

static struct {
  struct spinlock lock;
  uint64 tick_cached;
  int valid;
  struct mon_snapshot snap;
} mon_cache;

static struct {
  struct spinlock lock;
  struct mon_snapshot snap;
} mon_userbuf;

void
monitorinit(void)
{
  memset(&mon, 0, sizeof(mon));
  initlock(&mon_cache.lock, "monitor_cache");
  initlock(&mon_userbuf.lock, "monitor_userbuf");
  mon_cache.tick_cached = 0;
  mon_cache.valid = 0;
}

static uint64
safe_end_addr(uint64 start, int length)
{
  if(length <= 0)
    return start;

  uint64 len = (uint64)length;
  if(start >= MAXVA)
    return start;
  if(len > MAXVA - start)
    return MAXVA;
  return start + len;
}

static uint64
count_mapped_pages_range(pagetable_t pagetable, uint64 start, uint64 end_va)
{
  if(end_va <= start)
    return 0;
  if(start >= MAXVA)
    return 0;
  if(end_va > MAXVA)
    end_va = MAXVA;

  uint64 first = PGROUNDDOWN(start);
  uint64 last = PGROUNDUP(end_va);
  uint64 pages = 0;

  for(uint64 va = first; va < last; va += PGSIZE){
    pte_t *pte = walk(pagetable, va, 0);
    if(pte == 0)
      continue;
    if((*pte & PTE_V) == 0)
      continue;
    if(PTE_FLAGS(*pte) == PTE_V)
      continue;
    pages++;
  }

  return pages;
}

void
monitor_tick_user(void)
{
  __sync_fetch_and_add(&mon.total_ticks, 1);
  __sync_fetch_and_add(&mon.user_ticks, 1);
}

void
monitor_tick_kernel(void)
{
  __sync_fetch_and_add(&mon.total_ticks, 1);
  __sync_fetch_and_add(&mon.kernel_ticks, 1);
}

void
monitor_tick_idle(void)
{
  __sync_fetch_and_add(&mon.total_ticks, 1);
  __sync_fetch_and_add(&mon.idle_ticks, 1);
}

void
monitor_page_fault(void)
{
  __sync_fetch_and_add(&mon.page_faults, 1);
}

void
monitor_syscall(int num)
{
  if(num <= 0 || num >= MON_MAX_SYSCALLS)
    return;
  __sync_fetch_and_add(&mon.syscall_counts[num], 1);
}

void
monitor_proc_rw(struct proc *p, int is_write)
{
  if(p == 0)
    return;

  if(is_write)
    __sync_fetch_and_add(&p->mon_write_calls, 1);
  else
    __sync_fetch_and_add(&p->mon_read_calls, 1);
}

void
monitor_disk_rw(int write)
{
  if(write)
    __sync_fetch_and_add(&mon.disk_write_reqs, 1);
  else
    __sync_fetch_and_add(&mon.disk_read_reqs, 1);
}

void
monitor_uart_intr(void)
{
  __sync_fetch_and_add(&mon.uart_intrs, 1);
}

void
monitor_bcache_lookup(int hit)
{
  __sync_fetch_and_add(&mon.bcache_requests, 1);
  if(hit)
    __sync_fetch_and_add(&mon.bcache_hits, 1);
  else
    __sync_fetch_and_add(&mon.bcache_misses, 1);
}

void
monitor_log_commit(void)
{
  __sync_fetch_and_add(&mon.log_commits, 1);
}

void
monitor_inode_lock_delta(int delta)
{
  if(delta > 0){
    __sync_fetch_and_add(&mon.inode_locks_held, (uint64)delta);
  } else if(delta < 0){
    uint64 sub = (uint64)(-delta);
    while(1){
      uint64 old = __sync_fetch_and_add(&mon.inode_locks_held, 0);
      if(old == 0)
        return;
      if(sub > old)
        sub = old;
      if(__sync_bool_compare_and_swap(&mon.inode_locks_held, old, old - sub))
        return;
    }
  }
}

void
monitor_collect(struct mon_snapshot *snap)
{
  uint64 now_ticks;

  if(snap == 0)
    return;

  acquire(&tickslock);
  now_ticks = ticks;
  release(&tickslock);

  acquire(&mon_cache.lock);
  if(mon_cache.valid && mon_cache.tick_cached == now_ticks){
    memmove(snap, &mon_cache.snap, sizeof(*snap));
    release(&mon_cache.lock);
    return;
  }
  release(&mon_cache.lock);

  memset(snap, 0, sizeof(*snap));

  snap->total_ticks = mon.total_ticks;
  snap->user_ticks = mon.user_ticks;
  snap->kernel_ticks = mon.kernel_ticks;
  snap->idle_ticks = mon.idle_ticks;
  snap->page_faults = mon.page_faults;

  snap->disk_read_reqs = mon.disk_read_reqs;
  snap->disk_write_reqs = mon.disk_write_reqs;
  snap->uart_intrs = mon.uart_intrs;

  snap->bcache_requests = mon.bcache_requests;
  snap->bcache_hits = mon.bcache_hits;
  snap->bcache_misses = mon.bcache_misses;
  snap->log_commits = mon.log_commits;
  snap->inode_locks_held = mon.inode_locks_held;

  for(int i = 0; i < MON_MAX_SYSCALLS; i++)
    snap->syscall_counts[i] = mon.syscall_counts[i];

  snap->mem_total = PHYSTOP - PGROUNDUP((uint64)end);
  snap->mem_free = getfreemem();
  if(snap->mem_free > snap->mem_total)
    snap->mem_used = 0;
  else
    snap->mem_used = snap->mem_total - snap->mem_free;

  snap->active_files = fileactivecount();

  int out_i = 0;
  for(int i = 0; i < NPROC && out_i < MON_MAX_PROCS; i++){
    struct proc *p = &proc[i];

    acquire(&p->lock);
    if(p->state == UNUSED){
      release(&p->lock);
      continue;
    }

    struct mon_proc_entry *dst = &snap->procs[out_i];
    dst->pid = p->pid;
    dst->state = p->state;
    safestrcpy(dst->name, p->name, sizeof(dst->name));

    uint64 pages = count_mapped_pages_range(p->pagetable, 0, p->sz);
    int mmaps = 0;
    for(int vi = 0; vi < N_VMA; vi++){
      if(!p->vmas[vi].valid)
        continue;
      mmaps++;
      uint64 vma_end = safe_end_addr(p->vmas[vi].addr, p->vmas[vi].length);
      if(vma_end <= p->vmas[vi].addr)
        continue;
      pages += count_mapped_pages_range(p->pagetable,
                                        p->vmas[vi].addr,
                                        vma_end);
    }

    dst->pages = pages;
    dst->mmaps = mmaps;
    dst->read_calls = p->mon_read_calls;
    dst->write_calls = p->mon_write_calls;

    out_i++;
    release(&p->lock);
  }

  snap->proc_count = out_i;

  acquire(&mon_cache.lock);
  mon_cache.tick_cached = now_ticks;
  mon_cache.valid = 1;
  memmove(&mon_cache.snap, snap, sizeof(*snap));
  release(&mon_cache.lock);
}

int
monitor_copyout_snapshot(pagetable_t pagetable, uint64 useraddr)
{
  int ret;

  acquire(&mon_userbuf.lock);
  monitor_collect(&mon_userbuf.snap);
  ret = copyout(pagetable, useraddr, (char *)&mon_userbuf.snap, sizeof(mon_userbuf.snap));
  release(&mon_userbuf.lock);

  if(ret < 0)
    return -1;
  return 0;
}

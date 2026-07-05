// Physical memory allocator, for user processes,
// kernel stacks, page-table pages, and pipe buffers.

#include "types.h"
#include "param.h"
#include "memlayout.h"
#include "spinlock.h"
#include "riscv.h"
#include "defs.h"

void freerange(void *pa_start, void *pa_end);
void superfree(void *pa);

extern char end[];

struct run {
  struct run *next;
};

struct superrun {
  struct superrun *next;
};

#define NSUPERPAGE 8

struct {
  struct spinlock lock;
  struct run *freelist;
} kmem[NCPU];

struct {
  struct spinlock lock;
  struct superrun *freelist;
  uint64 start;
  uint64 end;
} supermem;

struct {
  struct spinlock lock;
  int count[PHYSTOP / PGSIZE];
} cow;

void
kinit()
{
  uint64 start, super_start, super_end;
#ifdef LAB_PGTBL
  uint64 reserve;
#endif

  for(int i = 0; i < NCPU; i++)
    initlock(&kmem[i].lock, "kmem");
  initlock(&supermem.lock, "supermem");
  initlock(&cow.lock, "cow");

  supermem.freelist = 0;
  supermem.start = 0;
  supermem.end = 0;

  start = PGROUNDUP((uint64)end);
#ifdef LAB_PGTBL
  super_end = SUPERPGROUNDDOWN(PHYSTOP);
  reserve = (uint64)NSUPERPAGE * SUPERPGSIZE;

  if(super_end <= start || super_end - start < SUPERPGSIZE){
    super_start = super_end;
  } else if(super_end - start > reserve){
    super_start = SUPERPGROUNDDOWN(super_end - reserve);
  } else {
    super_start = SUPERPGROUNDUP(start);
  }

  if(super_start < SUPERPGROUNDUP(start))
    super_start = SUPERPGROUNDUP(start);
  if(super_start > super_end)
    super_start = super_end;

  supermem.start = super_start;
  supermem.end = super_end;

  if(start < super_start)
    freerange((void*)start, (void*)super_start);
  if(super_end < PHYSTOP)
    freerange((void*)super_end, (void*)PHYSTOP);

  for(uint64 p = super_start; p + SUPERPGSIZE <= super_end; p += SUPERPGSIZE)
    superfree((void*)p);
#else
  // Outside pgtbl/superpage mode, return all RAM to 4KB allocator.
  super_start = SUPERPGROUNDDOWN(start);
  super_end = super_start;
  supermem.start = super_start;
  supermem.end = super_end;
  if(start < PHYSTOP)
    freerange((void*)start, (void*)PHYSTOP);
#endif
}

void
freerange(void *pa_start, void *pa_end)
{
  char *p = (char*)PGROUNDUP((uint64)pa_start);
  for(; p + PGSIZE <= (char*)pa_end; p += PGSIZE){
    acquire(&cow.lock);
    cow.count[(uint64)p / PGSIZE] = 1;
    release(&cow.lock);
    kfree(p);
  }
}

void
kfree(void *pa)
{
  struct run *r;
  int idx;
  int refs;

  if(((uint64)pa % PGSIZE) != 0 || (char*)pa < end || (uint64)pa >= PHYSTOP)
    panic("kfree");

  idx = (uint64)pa / PGSIZE;
  acquire(&cow.lock);
  if(cow.count[idx] <= 0)
    panic("kfree ref");
  cow.count[idx]--;
  refs = cow.count[idx];
  release(&cow.lock);

  if(refs > 0)
    return;

  memset(pa, 1, PGSIZE);
  r = (struct run*)pa;

  push_off();
  int cpu = cpuid();
  acquire(&kmem[cpu].lock);
  r->next = kmem[cpu].freelist;
  kmem[cpu].freelist = r;
  release(&kmem[cpu].lock);
  pop_off();
}

void
superfree(void *pa)
{
  struct superrun *r;

  if(((uint64)pa % SUPERPGSIZE) != 0 ||
     (uint64)pa < supermem.start ||
     (uint64)pa >= supermem.end)
    panic("superfree");

  memset(pa, 1, SUPERPGSIZE);
  r = (struct superrun*)pa;
  acquire(&supermem.lock);
  r->next = supermem.freelist;
  supermem.freelist = r;
  release(&supermem.lock);
}

void*
kalloc(void)
{
  struct run *r = 0;

  push_off();
  int cpu = cpuid();
  acquire(&kmem[cpu].lock);
  r = kmem[cpu].freelist;
  if(r){
    kmem[cpu].freelist = r->next;
    release(&kmem[cpu].lock);
  } else {
    release(&kmem[cpu].lock);
    for(int i = 0; i < NCPU; i++){
      if(i == cpu)
        continue;
      acquire(&kmem[i].lock);
      r = kmem[i].freelist;
      if(r){
        kmem[i].freelist = r->next;
        release(&kmem[i].lock);
        break;
      }
      release(&kmem[i].lock);
    }
  }
  pop_off();

  if(r){
    acquire(&cow.lock);
    cow.count[(uint64)r / PGSIZE] = 1;
    release(&cow.lock);
    memset((char*)r, 5, PGSIZE);
  }

  return (void*)r;
}

void*
superalloc(void)
{
  struct superrun *r;

  acquire(&supermem.lock);
  r = supermem.freelist;
  if(r)
    supermem.freelist = r->next;
  release(&supermem.lock);

  if(r)
    memset((char*)r, 5, SUPERPGSIZE);
  return (void*)r;
}

void
kaddcow(char *pa)
{
  acquire(&cow.lock);
  cow.count[(uint64)pa / PGSIZE]++;
  release(&cow.lock);
}

uint64
getfreemem(void)
{
  uint64 freespace = 0;
  struct run *r;

  for(int i = 0; i < NCPU; i++){
    acquire(&kmem[i].lock);
    for(r = kmem[i].freelist; r; r = r->next)
      freespace += PGSIZE;
    release(&kmem[i].lock);
  }

  return freespace;
}

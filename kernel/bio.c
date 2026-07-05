// Buffer cache.
//
// The buffer cache is a linked list of buf structures holding
// cached copies of disk block contents.  Caching disk blocks
// in memory reduces the number of disk reads and also provides
// a synchronization point for disk blocks used by multiple processes.
//
// Interface:
// * To get a buffer for a particular disk block, call bread.
// * After changing buffer data, call bwrite to write it to disk.
// * When done with the buffer, call brelse.
// * Do not use the buffer after calling brelse.
// * Only one process at a time can use a buffer,
//     so do not keep them longer than necessary.

#include "types.h"
#include "param.h"
#include "spinlock.h"
#include "sleeplock.h"
#include "riscv.h"
#include "defs.h"
#include "fs.h"
#include "buf.h"

#ifndef LAB_LOCK

struct {
  struct spinlock lock;
  struct buf buf[NBUF];

  // Linked list of all buffers, through prev/next.
  // Sorted by how recently the buffer was used.
  // head.next is most recent, head.prev is least.
  struct buf head;
} bcache;

void
binit(void)
{
  struct buf *b;

  initlock(&bcache.lock, "bcache");

  // Create linked list of buffers.
  bcache.head.prev = &bcache.head;
  bcache.head.next = &bcache.head;
  for(b = bcache.buf; b < bcache.buf+NBUF; b++){
    b->next = bcache.head.next;
    b->prev = &bcache.head;
    initsleeplock(&b->lock, "buffer");
    bcache.head.next->prev = b;
    bcache.head.next = b;
  }
}

static struct buf*
bget(uint dev, uint blockno)
{
  struct buf *b;

  acquire(&bcache.lock);

  // Is the block already cached?
  for(b = bcache.head.next; b != &bcache.head; b = b->next){
    if(b->dev == dev && b->blockno == blockno){
      monitor_bcache_lookup(1);
      b->refcnt++;
      release(&bcache.lock);
      acquiresleep(&b->lock);
      return b;
    }
  }

  monitor_bcache_lookup(0);

  // Not cached: recycle least-recently-used unused buffer.
  for(b = bcache.head.prev; b != &bcache.head; b = b->prev){
    if(b->refcnt == 0) {
      b->dev = dev;
      b->blockno = blockno;
      b->valid = 0;
      b->refcnt = 1;
      release(&bcache.lock);
      acquiresleep(&b->lock);
      return b;
    }
  }

  panic("bget: no buffers");
}

struct buf*
bread(uint dev, uint blockno)
{
  struct buf *b;

  b = bget(dev, blockno);
  if(!b->valid) {
    virtio_disk_rw(b, 0);
    b->valid = 1;
  }
  return b;
}

void
bwrite(struct buf *b)
{
  if(!holdingsleep(&b->lock))
    panic("bwrite");
  virtio_disk_rw(b, 1);
}

void
brelse(struct buf *b)
{
  if(!holdingsleep(&b->lock))
    panic("brelse");

  releasesleep(&b->lock);

  acquire(&bcache.lock);
  b->refcnt--;
  if (b->refcnt == 0) {
    b->next->prev = b->prev;
    b->prev->next = b->next;
    b->next = bcache.head.next;
    b->prev = &bcache.head;
    bcache.head.next->prev = b;
    bcache.head.next = b;
  }
  release(&bcache.lock);
}

void
bpin(struct buf *b)
{
  acquire(&bcache.lock);
  b->refcnt++;
  release(&bcache.lock);
}

void
bunpin(struct buf *b)
{
  acquire(&bcache.lock);
  b->refcnt--;
  release(&bcache.lock);
}

#else

#define HASH_NUM 13
#define HASH(id) ((id) % HASH_NUM)

struct hashbucket {
  struct spinlock lock;
  struct buf head;
};

struct {
  struct buf buf[NBUF];
  struct hashbucket bucket[HASH_NUM];
} bcache;

struct {
  int total_steals;
  int total_collisions;
  int total_loops;
} bstats;

void
binit(void)
{
  struct buf *b;
  struct hashbucket *buc;
  int bi = 0;

  for(buc = bcache.bucket; buc < bcache.bucket + HASH_NUM; buc++){
    initlock(&buc->lock, "bcache");
    buc->head.prev = &buc->head;
    buc->head.next = &buc->head;
  }

  // Spread buffers across buckets to reduce cold-start hotspot contention.
  for(b = bcache.buf; b < bcache.buf + NBUF; b++, bi++){
    int hid = bi % HASH_NUM;
    b->next = bcache.bucket[hid].head.next;
    b->prev = &bcache.bucket[hid].head;
    initsleeplock(&b->lock, "buffer");
    bcache.bucket[hid].head.next->prev = b;
    bcache.bucket[hid].head.next = b;
  }
}

static struct buf*
bget(uint dev, uint blockno)
{
  struct buf *b;
  int id = HASH(blockno);

  acquire(&bcache.bucket[id].lock);
  uint min_time = 0xffffffff;
  struct buf *free = 0;

  for(b = bcache.bucket[id].head.next; b != &bcache.bucket[id].head; b = b->next){
    if(b->dev == dev && b->blockno == blockno){
      monitor_bcache_lookup(1);
      b->refcnt++;
      release(&bcache.bucket[id].lock);
      acquiresleep(&b->lock);
      return b;
    }
  }

  monitor_bcache_lookup(0);

  for(b = bcache.bucket[id].head.prev; b != &bcache.bucket[id].head; b = b->prev){
    if(b->refcnt == 0 && b->time < min_time){
      min_time = b->time;
      free = b;
    }
  }

  if(free){
    free->dev = dev;
    free->blockno = blockno;
    free->valid = 0;
    free->refcnt = 1;
    release(&bcache.bucket[id].lock);
    acquiresleep(&free->lock);
    return free;
  }

  release(&bcache.bucket[id].lock);
  __sync_fetch_and_add(&bstats.total_steals, 1);

  for(int i = id, cycle = 0; cycle < HASH_NUM; cycle++) {
    struct buf *steal_buf = 0;
    i = (i + 1) % HASH_NUM;
    if(i == id)
      continue;

    __sync_fetch_and_add(&bstats.total_loops, 1);
    if(bcache.bucket[i].lock.locked){
      __sync_fetch_and_add(&bstats.total_collisions, 1);
      continue;
    }

    acquire(&bcache.bucket[i].lock);
    for(b = bcache.bucket[i].head.next; b != &bcache.bucket[i].head; b = b->next){
      if(b->refcnt == 0){
        steal_buf = b;
        break;
      }
    }

    if(!steal_buf){
      release(&bcache.bucket[i].lock);
      continue;
    }

    steal_buf->next->prev = steal_buf->prev;
    steal_buf->prev->next = steal_buf->next;
    release(&bcache.bucket[i].lock);

    acquire(&bcache.bucket[id].lock);
    for(b = bcache.bucket[id].head.next; b != &bcache.bucket[id].head; b = b->next){
      if(b->dev == dev && b->blockno == blockno){
        b->refcnt++;
        steal_buf->next = bcache.bucket[id].head.next;
        steal_buf->prev = &bcache.bucket[id].head;
        bcache.bucket[id].head.next->prev = steal_buf;
        bcache.bucket[id].head.next = steal_buf;
        release(&bcache.bucket[id].lock);
        acquiresleep(&b->lock);
        return b;
      }
    }

    steal_buf->next = bcache.bucket[id].head.next;
    steal_buf->prev = &bcache.bucket[id].head;
    bcache.bucket[id].head.next->prev = steal_buf;
    bcache.bucket[id].head.next = steal_buf;
    steal_buf->dev = dev;
    steal_buf->blockno = blockno;
    steal_buf->valid = 0;
    steal_buf->refcnt = 1;
    release(&bcache.bucket[id].lock);
    acquiresleep(&steal_buf->lock);
    return steal_buf;
  }

  panic("bget: no buffers");
}

struct buf*
bread(uint dev, uint blockno)
{
  struct buf *b;

  b = bget(dev, blockno);
  if(!b->valid) {
    virtio_disk_rw(b, 0);
    b->valid = 1;
  }
  return b;
}

void
bwrite(struct buf *b)
{
  if(!holdingsleep(&b->lock))
    panic("bwrite");
  virtio_disk_rw(b, 1);
}

void
brelse(struct buf *b)
{
  if(!holdingsleep(&b->lock))
    panic("brelse");

  releasesleep(&b->lock);

  int id = HASH(b->blockno);
  acquire(&bcache.bucket[id].lock);
  b->refcnt--;
  if (b->refcnt == 0) {
    acquire(&tickslock);
    b->time = ticks;
    release(&tickslock);
  }
  release(&bcache.bucket[id].lock);
}

void
bpin(struct buf *b)
{
  int id = HASH(b->blockno);
  acquire(&bcache.bucket[id].lock);
  b->refcnt++;
  release(&bcache.bucket[id].lock);
}

void
bunpin(struct buf *b)
{
  int id = HASH(b->blockno);
  acquire(&bcache.bucket[id].lock);
  b->refcnt--;
  release(&bcache.bucket[id].lock);
}

#endif

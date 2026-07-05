# xv6 系统监控仪表盘项目面试题与回答

> 本文档面向嵌入式/C++/操作系统方向面试，从最基础的试探性问题开始，逐步深入到源码细节和综合设计。

---

## 零、基础知识（面试试探性问题）

> 面试官通常从简单问题开始试探，确认你是否真的做过这个项目。不要一上来就讲架构，先把这些基础问题答好。

### 问：xv6 是什么？

**回答**：

```
xv6 是 MIT 开发的一个教学操作系统内核，它是 Unix v6 的简化复刻版，用 C 和 RISC-V 汇编实现。

核心特点：
- 代码量少：全部代码约 1 万行，适合教学
- 结构清晰：有进程调度、虚拟内存、文件系统、锁机制
- 运行在 QEMU 上：不需要真实硬件，课堂和自学都能跑

 xv6 和 Linux 的区别：
- xv6 是教学用，Linux 是工业级（几千万行代码）
- xv6 只有单处理器支持，Linux 支持多核
- xv6 没有完整的网络栈、用户管理、权限系统
- 但 xv6 覆盖了 OS 核心概念：进程、页表、syscall、文件系统、上下文切换
```

---

### 问：xv6 的进程是怎么切换的？

**回答**：

```
xv6 中进程切换的核心是"上下文切换"，发生在 scheduler() 和 yield() 之间。

【三个关键结构】

1. struct proc：每个进程的控制块，包含内核栈、页表、状态
2. struct context：保存寄存器，包含 ra/sp/s0~s11（调用者保存寄存器）
3. struct trapframe：陷入帧，保存用户态寄存器

【切换流程（简化版）】

当前 CPU 运行进程 A，要切换到进程 B：

1. A 调用 yield()，把 CPU 让给调度器
2. scheduler() 找到 RUNNABLE 的进程 B
3. swtch(&A->context, &B->context)
   - 把 A 的寄存器保存到 A->context
   - 从 B->context 恢复 B 的寄存器（尤其是 sp 和 ra）
4. 现在 CPU 在 B 的内核栈上运行，从 B 停止的地方继续

【关键代码】

// kernel/proc.c
void
scheduler(void)
{
  for(;;){
    int found = 0;
    for(p = proc; p < &proc[NPROC]; p++){
      if(p->state != RUNNABLE)
        continue;
      found = 1;
      c->proc = p;
      p->state = RUNNING;
      swtch(&c->context, &p->context);  // 切换到 B
      c->proc = 0;
    }
  }
}

swtch 是用汇编写的（kernel/swtch.S）：
  // 保存当前上下文到 a0（old）
  // 从 a1（new）恢复上下文
  // 返回到新上下文的 ra 地址（即新进程上次停止的位置）
```

---

### 问：xv6 的虚拟内存是怎么组织的？

**回答**：

```
xv6 为每个进程维护独立的页表（satp 寄存器指向）。

【用户地址空间布局（从低到高）】

  0x00000000  ┌─────────────────┐
               │  TRAPFRAME       │  (1 页，存放用户陷阱帧)
  0x0x3FFFFFF  ├─────────────────┤
               │  TRAPFRAME       │
  0x3FFFFFF  ┌─────────────────┤
               │                 │
               │  用户代码/数据/堆   │  (从 0 开始向上增长)
               │                 │
               │       ↓         │
               │     sbrk()      │
               │                 │
  0x80000000  └─────────────────┘
               │  内核             │  (高地址，所有进程共享同一内核映射)
  0xFFFFFFFF  └─────────────────┘

【页表工作原理】

RISC-V 有三级页表（Sv39）：
- 每级页表 512 项，每项 8 字节（512 × 8 = 4KB = 1 页）
- 虚拟地址分三段：PDX2 / PDX1 / PDX0，各 9 位
- 最后 12 位是页内偏移（PGSIZE=4KB）

【关键宏和函数】

- PGROUNDUP(addr)：向上按页对齐
- PGROUNDDOWN(addr)：向下按页对齐
- PTE_V：有效位，表示页表项指向下一级或物理页
- PTE_R/W/X：读/写/执行权限
- walk(pagetable, va, alloc)：查页表，返回 PTE 指针

【我的项目里的页表操作】

在统计进程页数时，我用 walk() 逐级查找有效 PTE：

  pte_t *pte = walk(pagetable, va, 0);
  if(pte && (*pte & PTE_V) && (*pte & PTE_R || *pte & PTE_W || *pte & PTE_X))
      pages++;  // 有效映射，统计进来

不能直接用 p->sz / PGSIZE，因为 lazy allocation 下 sz 只是目标大小，不是实际分配页数。
```

---

### 问：xv6 的系统调用是怎么工作的？

**回答**：

```
【用户态调用路径】

用户程序调用 fork() → libc 包装函数 → 执行 ecall 指令
→ 触发机器模式硬件陷入 → 进入内核 trampoline 代码
→ 进入 usertrap() → 根据 scause 判断是 syscall

【内核处理路径】

usertrap() 判断 scause == 8（syscall）：

  if(which_dev == 2) yield();  // timer 中断
  
  else if(scause == 8){  // syscall
    int num = p->trapframe->a7;  // 系统调用号
    if(num > 0 && num < NELEM(syscalls) && syscalls[num])
      p->trapframe->a0 = syscalls[num]();  // 调用实现
  }

【返回路径】

执行完 syscall 后：
- usertrap 返回到 uservec
- 从 trapframe 恢复用户寄存器
- sret 返回用户态继续执行

【我的项目在 syscall 里的打点】

在 syscall() 函数中，每个系统调用完成后计数：

  if(num > 0 && num < NELEM(syscalls) && syscalls[num]) {
      p->trapframe->a0 = syscalls[num]();
      monitor_syscall(num);           // 全局计数 +1
      if(num == SYS_read)
          monitor_proc_rw(p, 0);      // 进程 read 计数 +1
      else if(num == SYS_write)
          monitor_proc_rw(p, 1);      // 进程 write 计数 +1
  }

这里关键是：先调用 syscalls[num]()，再计数。
如果先计数，syscall 内部失败时也会被统计进来。
```

---

### 问：xv6 的锁是怎么实现的？

**回答**：

```
xv6 使用自旋锁（spinlock）。

【自旋锁原理】

acquire()：
  while(__sync_lock_test_and_set(&lk->locked, 1))
    ;  // 一直循环，直到拿到锁

release()：
  __sync_lock_release(&lk->locked, 0);

RISC-V 的 lr/sc（load-reserved/store-conditional）保证了这个操作的原子性。

【我的项目里的锁】

内核全局监控数据 mon 也有自己的锁：

  acquire(&mon.lock);
  mon.user_ticks++;
  release(&mon.lock);

这里用的是 __sync_fetch_and_add，更简洁：
  __sync_fetch_and_add(&mon.user_ticks, 1);
  // 原子加 1，不需要手动拿锁

但进程页数扫描等复杂操作，还是需要锁保护 mon_userbuf.lock。
```

---

### 问：xv6 的文件系统是怎么工作的？

**回答**：

```
【xv6 文件系统层次（从高到低）】

  用户程序（open/read/write）
    ↓
  文件描述符层（file.c）f->op->read/write
    ↓
  inode 层（fs.c）iip->readi/writei
    ↓
  日志层（log.c）begin_op/commit
    ↓
  缓冲区缓存层（bio.c）bread/bwrite
    ↓
  磁盘驱动（virtio_disk.c）

【我的项目在这条链路上的打点】

- virtio_disk_rw()：disk_read_reqs / disk_write_reqs++
- bio.c bget()：bcache_hits++ / bcache_misses++
- log.c commit()：log_commits++
- ilock/iunlock()：inode_locks_held +=1 / -=1
- file.c fileactivecount()：统计 ref>0 的文件数

【xv6 的日志机制】

文件系统操作不是直接写磁盘，而是：
1. begin_op()：申请日志空间
2. writei()：写入日志缓冲区
3. end_op()：等待日志落盘
4. commit()：把日志应用到真实 block

这样 crash 后可以恢复，这是 xv6 的 crash-safe 设计。
```

---

### 问：什么是 page fault？你在项目里怎么处理的？

**回答**：

```
【page fault 是什么】

当进程访问一个虚拟地址，但对应的物理页还没有分配时，
CPU 会触发 page fault（异常编号 13=读，15=写）。

xv6 原本的 lazy allocation（sbrk 只是增大 sz，不真正分配页），
就是在 page fault 时才真正分配。

【我的项目在 page fault 中的处理】

在 trap.c 中：

  else if(r_scause() == 13 || r_scause() == 15) {
      monitor_page_fault();  // 统计计数
      uint64 va = r_stval();  // 拿到出错的虚拟地址
      int write = (r_scause() == 15);

      // 先走 lazy/COW（来自 pgtbl 实验）
      if(handle_user_page_fault(p->pagetable, va, write, p->sz) < 0){
          // 失败再走 mmap VMA 回填（来自 mmap 实验）
          for(int i = 0; i < N_VMA; i++){
              if(tmp->valid && va >= tmp->addr && va < tmp->addr + tmp->length){
                  // 从文件 offset 读一页，回填到 va
                  readi(v->f->ip, 0, (uint64)mem, v->offset + ..., PGSIZE);
                  mappages(p->pagetable, va_aligned, PGSIZE, (uint64)mem, pte_flags);
              }
          }
      }
  }

这里的处理顺序很重要：lazy/COW 优先，mmap 兜底。
```

---

### 问：QEMU 和 xv6 是什么关系？

**回答**：

```
xv6 本身是可以运行在真实 RISC-V 硬件上的，
但教学/开发时通常用 QEMU 来模拟 RISC-V 环境。

【QEMU 在项目里的作用】

QEMU 模拟了一个虚拟的 RISC-V 系统：
- 模拟 CPU（RV64GC）
- 模拟 virtio 磁盘
- 模拟串口（UART）
- 提供内存和 I/O 空间

【启动命令】

  make qemu
  # 等价于运行 qemu-system-riscv64 -machine virt ...
  # 加载 kernel 和 fs.img
  # 串口连接到当前终端

【我的项目里 QEMU 的特殊用法】

在 TCP GUI 方案中，我用 QEMU 的 chardev logfile 功能：

  -serial mon:stdio
  -serial file:target/monitor/qemu-console.log

这样 QEMU 把串口数据镜像到一个文件，
bridge 只需要读这个文件，不需要接管交互。

这样做的好处是：
- QEMU 直连终端，交互体验和普通 make qemu 完全一样
- bridge 只读文件，不影响交互稳定性
```

---

## 一、项目经历深挖

### Q1：详细介绍一下你最有挑战性的项目？

**回答**：

```
我最有挑战性的项目是基于 xv6 做的系统监控仪表盘和多实验功能集成。

背景上，xv6 原始系统的可观测性很弱，调试内核时只能靠临时 printf 或测试失败结果推断内部状态。我希望做一个类似 Linux top 的工具，把进程、内存、设备 I/O、文件系统和系统调用接口这五类核心状态实时展示出来。

我的任务主要有三块。第一是在内核里设计低侵入采集点，比如在 trap.c 统计 user/kernel/idle tick 和 page fault，在 syscall.c 统计 syscall，在 virtio_disk.c 统计磁盘读写，在 bio.c 统计缓存命中率。第二是设计统一数据结构和系统调用，我定义了 struct mon_snapshot 和 SYS_monstat=29，用一次系统调用把所有指标导出到用户态。第三是做展示和工程化，先实现 xv6top 终端仪表盘，后来又做了 xv6mond + TCP bridge + GUI，解决 shell 交互和监控窗口并行的问题。

技术难点主要有两个。第一个是内核安全性，监控本身不能影响原系统运行。我加了同 tick 快照缓存，避免高频调用反复扫描页表；快照大对象改用静态缓冲，避免内核栈溢出；VMA 统计做地址溢出保护。第二个是和 total 分支的多实验能力兼容，比如 lazy/COW 和 mmap 都要处理 page fault，我采用"先 lazy/COW，失败再 mmap VMA 回填"的链路；多个实验系统调用号冲突，我统一分配了 22~29 的编号。

结果上，项目实现了 xv6 内部 xv6top 和主机侧 GUI 两种监控方式，能看到 CPU、内存、缺页、磁盘、UART、缓存命中率、inode 锁、活跃文件、Top syscall 和进程表。
```

---

### Q2：这个项目和普通打印日志有什么区别？

**回答**：

```
普通日志是事件驱动的，适合定位某个点，但不适合持续观察系统状态。我这个项目做的是结构化快照，内核把多个子系统的指标统一聚合到 mon_snapshot，用户态通过差分计算速率，可以连续观察趋势。比如磁盘请求、page fault、Top syscall 都不是单行日志能直观看出来的。

另外日志通常会污染输出，甚至影响严格测试。我在 host GUI 方案里用 APC 隐藏控制串传输 MON|...，终端不显示，但 bridge 能从 QEMU 原始日志解析，这比直接 printf 更适合长期运行。
```

---

### Q3：为什么不每个模块单独做一个系统调用？

**回答**：

```
主要是为了保证状态一致性和接口简单。如果 CPU、内存、进程、文件系统各自一个系统调用，用户态读到的是不同时间点的数据，做差分时会有不一致。统一 monstat 一次 copyout，至少保证同一份快照里的字段来自同一次采集逻辑。

同时系统调用越多，用户态刷新一次就要陷入内核多次，开销也更高。监控器本身应该低扰动，所以我选择单 syscall 聚合。
```

---

### Q4：监控代码会不会改变原系统行为？

**回答**：

```
设计原则是只在关键路径末端计数，不改变控制流。比如 virtio_disk_rw() 中知道是读还是写之后递增计数，然后继续原来的 descriptor 分配和提交；bget() 只在 hit/miss 分支加计数；syscall() 执行完真正系统调用后再计数。

有些地方需要锁或原子操作，但我尽量不引入长临界区。全局计数使用 __sync_fetch_and_add，快照扫描发生在用户主动调用 monstat 时，不阻塞普通路径。
```

---

### Q5：你怎么验证这个仪表盘设计是正确的？怎么判断它反映的性能是真实的？

**回答**：

```
我会分四层验证：指标口径验证、对照负载验证、回归测试验证、低扰动验证。

第一层是指标口径验证，也就是先证明每个指标的来源是明确的。比如 CPU 不是随便算百分比，而是从 user_ticks/kernel_ticks/idle_ticks 的差分得到；磁盘 I/O 来自 virtio_disk_rw() 的读写请求计数；bcache 命中率来自 bget() 的 hit/miss 分支；Top syscall 来自 syscall() 分发表后的全局计数。每个显示字段都能反推到一个源码采集点。

第二层是对照负载验证，也就是跑能预期触发某类指标的程序，看仪表盘是否按预期变化。比如执行 cat、find、usertests 时，read/open/fstat 等 syscall 应该上升，磁盘读请求和 bcache 请求应该增加；运行 mmap 测试或访问新映射页时，page fault 应该增长；后台运行 xv6mond 时，GUI 应该收到数据，但 shell 不应该出现可见的 MON| 刷屏。

第三层是和测试结果对照。比如 grade-lab-thread 功能项通过，说明监控打点没有破坏 thread 实验；make -j4 kernel/kernel fs.img 能通过，说明接口和用户程序构建链路是完整的。

第四层是低扰动验证。监控器本身会制造负载，所以要避免把自己的影响当成系统性能。我做了三个处理：monstat 同一 tick 复用缓存，避免高频刷新反复扫页表；xv6top 统计 Top syscall 时过滤 SYS_monstat，避免自激；xv6mond 使用 APC 隐藏输出，避免串口刷屏影响 shell 交互和测试输出。
```

---

## 二、业务场景/需求类提问

### Q1：这个监控器具体解决什么需求？

**回答**：

```
它解决 xv6 内核运行时缺少统一观测的问题。比如做 mmap 或 COW 时，我想知道 page fault 是否增长；跑文件系统测试时，我想知道磁盘请求和 bcache 命中率；做 syscall 实验时，我想看哪些系统调用最频繁。原始 xv6 没有这些接口，所以我把观测能力补齐。
```

### Q2：为什么选进程、内存、设备、文件、接口这五类指标？

**回答**：

```
这五类基本对应操作系统的核心功能。进程表示调度和执行流，内存表示页表和物理页资源，设备表示外部 I/O，文件表示持久化和缓存，接口表示系统调用入口。面试中也可以说，这是按 OS 课程的主线来设计监控维度，而不是随便挑指标。
```

### Q3：项目最终用户是谁？

**回答**：

```
第一类是开发者，在 QEMU 里调试 xv6 内核时用它观察系统状态。第二类是学习者，通过监控器把抽象的 OS 概念和真实源码路径对应起来，比如一次 mmap 缺页会导致 page fault 增长、VMA 回填、进程页数变化。
```

### Q4：为什么要做 host GUI，而不是只做 xv6top？

**回答**：

```
xv6top 会占用 xv6 当前终端，适合单独观察，但不适合一边运行 shell 命令一边监控。host GUI 的目标是"监控窗口独立显示，xv6 shell 继续可交互"。当前实现没有新增 xv6 设备驱动，而是先复用 UART 日志，通过 host bridge 做逻辑分流，成本低且风险可控。
```

### Q5：当前项目还有什么限制？

**回答**：

```
当前 TCP GUI 方案仍然复用 QEMU 串口输出，只是通过 APC 控制串和 host bridge 做逻辑分离，还不是物理独立通道。如果极端情况下串口输出特别混杂，仍可能有解析压力。后续可以升级为 virtio-serial 独立通道，或者在引入网络栈后通过 UDP/TCP 发指标。
```

---

## 三、改进前后对比（面试核心问题）

> 这是面试官最喜欢的追问方式：改进前是什么？改进后是什么？怎么改的？

### 问：内核监控接口，改进前和改后是什么？

**回答**：

```
【改进前（原始 xv6）】

原始 xv6 没有任何系统调用可以导出内核状态。调试内核只能：
1. 在关键位置加 printf，然后重新编译
2. 运行测试，根据输出推断内部状态
3. 用 gdb 断点调试（但需要特殊配置）

这些方法的问题：
- printf 污染输出，影响测试结果
- 每次改源码都要重新编译内核
- 只能观察特定点，无法持续观测趋势

【改进后（新增 monstat 系统调用）】

新增 SYS_monstat=29，一次调用返回完整的 struct mon_snapshot：

  typedef struct mon_snapshot {
      uint64 user_ticks, kernel_ticks, idle_ticks;
      uint64 page_faults;
      uint64 disk_read_reqs, disk_write_reqs;
      uint64 bcache_hits, bcache_misses;
      uint64 syscall_counts[64];
      struct mon_proc_entry procs[NPROC];
      ...  // 其他字段
  } mon_snapshot;

【怎么做的】

在 syscall.h 新增编号：
  #define SYS_monstat 29

在 syscall.c 新增分发表项：
  [SYS_monstat] sys_monstat,

在 sysproc.c 新增内核入口：
  uint64 sys_monstat(void) {
      uint64 useraddr;
      if(argaddr(0, &useraddr) < 0) return -1;
      return monitor_copyout_snapshot(myproc()->pagetable, useraddr);
  }

在 user.h 新增用户态桩函数（usys.pl 自动生成）：
  int monstat(struct mon_snapshot *s);

核心是 monitor_copyout_snapshot() 用 copyout 把内核快照安全传到用户态。
```

---

### 问：CPU 利用率统计，改进前和改后是什么？

**回答**：

```
【改进前】

原始 xv6 在 trap.c 中只有 timer tick 和 yield()，没有区分 CPU 时间花在哪里。
用户态和内核态分别跑了多少 tick，根本无法观测。

【改进后】

在 trap.c 的 timer interrupt 路径中打三个点：

  // usertrap() 中：用户态定时中断
  if(which_dev == 2) {
      monitor_tick_user();  // 用户态 tick +1
      yield();
  }

  // kerneltrap() 中：有运行中进程
  if(which_dev == 2){
      struct proc *p = myproc();
      if(p != 0 && p->state == RUNNING){
          monitor_tick_kernel();  // 内核 tick +1
          yield();
      } else {
          monitor_tick_idle();    // 空闲 tick +1
      }
  }

【用户态怎么用】

  monstat(&cur);
  sleep(10);
  monstat(&next);
  busy_ticks = (next.user_ticks - cur.user_ticks)
              + (next.kernel_ticks - cur.kernel_ticks);
  total_ticks = busy_ticks + (next.idle_ticks - cur.idle_ticks);
  cpu_busy_pct = busy_ticks * 100 / total_ticks;

【改进的关键】

内核不直接算百分比，因为：
1. 百分比依赖于采样窗口，不同窗口差分结果不同
2. 内核应该简单记录事实（累计 tick），用户态决定怎么看（差分窗口）
```

---

### 问：进程页数统计，改进前和改后是什么？

**回答**：

```
【改进前】

如果直接用 p->sz / PGSIZE，会有三个问题：

1. lazy allocation：sbrk() 只增大 sz，页还没分配，用 sz 算出来是错的
2. COW 共享页：fork 后父子进程共享物理页，各自用 sz 算会把共享页算两次
3. mmap 区间：mmap 从 MAXVA 附近向下找空间，不在 sz 范围内

【改进后】

逐页 walk 页表，只统计有有效映射的页：

  uint64 pages = 0;

  // 普通用户地址空间 [0, p->sz)
  for(uint64 va = 0; va < p->sz; va += PGSIZE){
      pte_t *pte = walk(p->pagetable, va, 0);
      if(pte && (*pte & PTE_V) && !((*pte & PTE_R)==0 && (*pte & PTE_U)==0))
          pages++;
  }

  // mmap VMA 区间
  for(int i = 0; i < N_VMA; i++){
      if(!p->vmas[i].valid) continue;
      for(uint64 va = p->vmas[i].addr;
          va < p->vmas[i].addr + p->vmas[i].length;
          va += PGSIZE){
          pte_t *pte = walk(p->pagetable, va, 0);
          if(pte && (*pte & PTE_V)) pages++;
      }
  }

【改进的关键】

walk() 返回的是真实映射状态，不受 lazy/COW/mmap 影响。
```

---

### 问：bcache 命中率统计，改进前和改后是什么？

**回答**：

```
【改进前】

原始 xv6 的 bio.c 中，bget() 函数有命中和未命中两个分支，
但没有任何计数器。无法知道缓存是否有效。

【改进后】

在 bio.c 的 bget() 中，在两个分支分别打点：

  for(b = bcache.head.next; b != &bcache.head; b = b->next){
      if(b->dev == dev && b->blockno == blockno){
          monitor_bcache_lookup(1);  // 命中
          b->refcnt++;
          release(&bcache.lock);
          acquiresleep(&b->lock);
          return b;
      }
  }
  monitor_bcache_lookup(0);  // 未命中

bcache_lookup(1) 时 mon.bcache_hits++
bcache_lookup(0) 时 mon.bcache_misses++

【命中率计算】

  hit_pct = bcache_hits * 100 / (bcache_hits + bcache_misses)

如果 bcache_misses 很多，说明需要调整 bcache 大小或替换策略。
```

---

### 问：Top syscall 统计，改进前和改后是什么？

**回答**：

```
【改进前】

原始 xv6 的 syscall.c 中，syscall() 执行后没有任何统计，
无法知道哪些系统调用最频繁。

【改进后】

在 syscall() 执行完后立即计数：

  if(num > 0 && num < NELEM(syscalls) && syscalls[num]) {
      p->trapframe->a0 = syscalls[num]();
      monitor_syscall(num);           // 全局计数数组 +1
      if(num == SYS_read)
          monitor_proc_rw(p, 0);      // 进程 read +1
      else if(num == SYS_write)
          monitor_proc_rw(p, 1);      // 进程 write +1
  }

【TopN 排序（在用户态 xv6top 中）】

  struct syscall_record {
      int num;
      uint64 delta;  // 窗口内调用次数
  } records[64];

  // 填充 records，计算 delta
  for(int i = 1; i < 64; i++){
      if(i == SYS_monstat) continue;  // 跳过自己
      records[i].num = i;
      records[i].delta = delta_u64(cur.syscall_counts[i],
                                    prev.syscall_counts[i]);
  }

  // 简单插入排序取前 3
  qsort(records, 64, sizeof(records[0]), cmp_delta);
  for(int i = 0; i < 3; i++)
      printf("  %s: %lld/s\n", syscall_name(records[i].num),
             records[i].delta);
```

---

### 问：内核栈溢出问题，改进前和改后是什么？

**回答**：

```
【改进前】

struct mon_snapshot 大约 4240 字节。
旧版实现里 sys_monstat() 中写了：

  uint64
  sys_monstat(void)
  {
      struct mon_snapshot snap;  // 局部变量，约 4KB
      uint64 useraddr;
      ...
      monitor_collect(&snap);   // 填充快照（扫描进程表、walk页表）
      copyout(pagetable, useraddr, (char *)&snap, sizeof(snap));
      return 0;
  }

xv6 每个进程的内核栈只有一页（4KB）。
加上 monitor_collect() 中的递归调用、局部变量、锁操作，开销超过 4KB，
导致 kernel stack overflow，触发 scause=0xf（store/AMO access fault）。

错误信息：
  scause 0x000000000000000f
  sepc=0x0000000080007946 stval=0x0000003fffff8000
  panic: kerneltrap

【改进后】

把大对象从栈移到静态存储区：

  static struct {
      struct spinlock lock;
      struct mon_snapshot snap;
  } mon_userbuf;

  int monitor_copyout_snapshot(pagetable_t pagetable, uint64 useraddr)
  {
      acquire(&mon_userbuf.lock);
      monitor_collect(&mon_userbuf.snap);  // 写静态区，不压栈
      int ret = copyout(pagetable, useraddr,
                        (char *)&mon_userbuf.snap, sizeof(mon_userbuf.snap));
      release(&mon_userbuf.lock);
      return ret;
  }

用户态 xv6top 也做同样处理：

  static struct mon_snapshot prev_snap;  // 栈 → 静态
  static struct mon_snapshot cur_snap;
```

---

### 问：Top syscall 自激污染，改进前和改后是什么？

**回答**：

```
【改进前】

xv6top 每秒调用一次 monstat。
syscall() 中的 monitor_syscall() 会把 monstat 也计入全局计数。
导致 Top syscall 总是显示 monstat，失去了观测业务调用的意义。

【改进后】

在 xv6top 的排序逻辑中，跳过 SYS_monstat：

  for(int i = 1; i < MON_MAX_SYSCALLS; i++){
      if(i == SYS_monstat) continue;  // 跳过监控自己
      uint64 d = delta_u64(cur_snap.syscall_counts[i],
                           prev_snap.syscall_counts[i]);
      ...
  }

这样 Top syscall 展示的是业务负载，比如 read/write/open，
而不是监控器本身。
```

---

### 问：串口刷屏问题，改进前和改后是什么？

**回答**：

```
【改进前】

xv6mond 每秒打印一行监控摘要：

  printf("tick=%d cpu_busy=%d mem_used=%d pf=%d disk=%d\n", ...);

如果后台运行（xv6mond -i 10 &），这些输出会混入 xv6 shell，
导致输入命令被截断或显示混乱，影响正常使用。

【改进后】

用 APC（Application Program Command）控制串隐藏协议：

  printf("\033_MON|tick=%d|cpu_busy=%d|...\033\\");

APC 控制串格式：
  ESC _ <payload> ESC \
  (ESC = 0x1B, \ = 0x5C)

普通终端收到 ESC _ 后进入 passthrough 模式，
到 ESC \ 之前的内容不显示在终端上。
所以 shell 看不到 MON|，但 QEMU 的串口日志保留了原始字节。

bridge 从日志文件中解析出 MON| 行，转发 TCP 给 GUI。
```

---

## 四、架构设计/具体实现类提问

### Q1：整体架构怎么设计？

**回答**：

```
我把它分成采集层、聚合层、接口层和展示层。

采集层是在内核现有路径打点：trap.c 负责 CPU tick 和 page fault，syscall.c 负责系统调用统计，virtio_disk.c/uart.c 负责设备，bio.c/log.c/fs.c/file.c 负责文件系统指标。

聚合层是 kernel/monitor.c，维护全局计数器 mon，并在 monitor_collect() 中扫描进程表、页表、VMA 和 file table，生成 mon_snapshot。

接口层是 monstat 系统调用，打通 syscall.h/syscall.c/sysproc.c/usys.pl/user.h。

展示层有两个：xv6top 在 xv6 终端显示；xv6mond 输出协议，host 侧 mon_tcp_bridge.py 转发，mon_gui.py 显示 GUI。
```

---

### Q2：mon_snapshot 里有哪些核心字段？

**回答**：

```
它包含几类字段。CPU 有 total_ticks/user_ticks/kernel_ticks/idle_ticks；内存有 mem_total/mem_used/mem_free/page_faults；设备有 disk_read_reqs/disk_write_reqs/uart_intrs；文件系统有 bcache_requests/bcache_hits/bcache_misses/log_commits/inode_locks_held/active_files；接口有 syscall_counts[64]；进程表有 proc_count 和每个进程的 pid/state/name/pages/mmaps/read_calls/write_calls。
```

---

### Q3：CPU 使用率怎么计算？

**回答**：

```
内核不直接维护百分比，而是维护 tick 计数。trap.c 在用户态定时中断路径调用 monitor_tick_user()，在 kernel trap 的 timer interrupt 中，如果当前有 RUNNING 进程就记 kernel tick，否则记 idle tick。用户态 xv6top 取两次快照，用差分窗口计算：

  busy = delta(user_ticks) + delta(kernel_ticks)
  total = busy + delta(idle_ticks)
  busy_pct = busy * 100 / total

这种做法比保存瞬时百分比更稳，因为速率都在用户态统一差分。
```

---

### Q4：进程页数怎么统计？为什么不是直接用 p->sz / PGSIZE？

**回答**：

```
不能直接用 p->sz / PGSIZE，因为 p->sz 表示虚拟地址空间大小，不等于实际物理页数量。lazy allocation 下很多页还没分配；COW 下多个进程可能共享物理页；mmap 区间也不一定都已经 fault in。

所以我在 monitor_collect() 中调用 count_mapped_pages_range()，逐页 walk 页表，只统计有效叶子 PTE。普通用户地址空间统计 [0, p->sz)，mmap 则遍历有效 VMA 区间统计。
```

---

### Q5：bcache 命中率怎么来的？

**回答**：

```
在 bio.c::bget() 里，先遍历缓存块。如果找到同一个 dev/blockno，说明命中，调用 monitor_bcache_lookup(1)；如果遍历后没找到，需要回收 buffer，就调用 monitor_bcache_lookup(0)。用户态显示时用：

  hit_pct = bcache_hits * 100 / bcache_requests
```

---

### Q6：为什么 monstat 要用静态缓冲？

**回答**：

```
因为 struct mon_snapshot 很大，大约 4KB 多，而 xv6 的 kernel stack 每个进程只有一页。旧版本在 sys_monstat() 或 monitor_collect() 里放局部大对象，运行 xv6top 时触发过 kerneltrap。所以我把 copyout 路径改成 monitor_copyout_snapshot()，里面用带锁静态缓冲 mon_userbuf.snap。
```

---

### Q7：同 tick 缓存怎么防止高频调用？

**回答**：

```
monitor_collect() 先读取全局 ticks。如果 mon_cache.valid 且 tick_cached == now_ticks，就直接把缓存快照复制给调用者。否则才重新扫描进程、页表和 file table，最后更新缓存。

这样即使有恶意进程在一个 tick 内反复调用 monstat，最多也只触发一次重扫描。
```

---

### Q8：host TCP bridge 为什么读取日志文件，而不是直接接管 QEMU stdin/stdout？

**回答**：

```
早期尝试过管道/脚本注入，但会破坏交互 TTY，输入命令有时被启动日志打碎。最终方案让 QEMU 仍然直连当前终端，保持和普通 make qemu 一样的交互；同时用 QEMU chardev 的 logfile 镜像串口流，bridge 只读日志文件，不接管输入输出。

这个方案工程风险小，用户体验也稳定。
```

---

## 五、调试 debug 细节类提问

### Q1：这个项目中遇到的最大困难是什么？怎么解决？

**回答**：

```
最大困难是 xv6top 一启动就内核崩溃，打印类似：

  scause 0x000000000000000f
  sepc=0x0000000080007946 stval=0x0000003fffff8000
  panic: kerneltrap

我一开始怀疑是 copyout 地址非法，后来顺着 sepc 和调用链看，发现崩溃发生在 monstat 路径。再检查结构体大小，struct mon_snapshot 包含 procs[NPROC] 和 syscall_counts[64]，大约 4KB 多。旧实现里内核栈上有局部 struct mon_snapshot snap，而 xv6 kernel stack 本来就只有一页，再叠加函数调用就溢出了。

解决方式是内核侧去栈化：新增 monitor_copyout_snapshot()，用带锁静态缓冲 mon_userbuf.snap 生成快照并 copyout；用户态 xv6top/xv6mond 也把 prev_snap/cur_snap 改成文件级静态变量，避免用户栈压力。修复后 xv6top 能正常刷新，不再出现 kerneltrap。
```

---

### Q2：你从这个 bug 里学到了什么？

**回答**：

```
最大的收获是内核代码里不能只看逻辑正确，还要对资源边界敏感。xv6 的 kernel stack 很小，大结构体、递归、深调用链都可能出问题。以后我会先关注对象大小、栈使用、锁范围和 copyin/copyout 边界，而不是只看功能路径。
```

---

### Q3：调试这个问题花了多久？

**回答**：

```
大概几个小时。前期花时间在排除 copyout 地址、页表 walk 和 VMA 统计，最后通过结构体大小和崩溃路径确认是栈溢出。修复本身不复杂，关键是定位思路从"是不是某个指针错了"转到"内核栈空间是否足够"。
```

---

### Q4：还有哪些典型调试经历？

**回答**：

```
还有一个是 TCP GUI 方案。早期我想自动启动 xv6mond，结果命令输入和 xv6 启动日志交织，出现 exec ... failed。后来改成不自动注入命令，保持 QEMU 直连终端，用户进入 shell 后手工执行 xv6mond -i 10 &。这样虽然少了一点自动化，但稳定性明显提升。

另一个是终端刷屏问题。xv6mond 后台运行时不断输出 MON|...，shell 基本不可用。最后用 APC 控制串隐藏协议，让终端不显示，但 host bridge 仍能从原始日志解析。
```

---

### Q5：如果监控数据错了，你会怎么排查？

**回答**：

```
我会按"采集点、聚合层、用户态差分、展示层"分段排查。比如磁盘指标不变，先确认 virtio_disk_rw() 是否调用 monitor_disk_rw()；再确认 monitor_collect() 是否把 mon.disk_read_reqs 写进快照；然后看 xv6top 差分是不是用错字段；最后看显示单位是不是算错。

如果是 GUI 不更新，我会先看 QEMU 日志里有没有 APC 或 MON|，再看 bridge 是否打印 [bridge] listening 和是否有客户端连接，最后看 GUI 的 parse_mon() 是否解析到了字段。
```

---

### Q6：如何证明不是监控器破坏了原系统？

**回答**：

```
一方面从设计上证明：采集点只递增计数，不改变原控制流，monstat 失败只返回 -1，不 panic。另一方面跑回归验证：至少编译 kernel/kernel fs.img，再跑相关实验测试，比如 thread 功能项通过。对答案文件缺失这种非功能项要区分开，不能误判成监控引入的 bug。
```

---

## 六、具体技术类高频追问

### Q1：copyout 和普通指针赋值有什么区别？

**回答**：

```
内核不能直接相信用户传进来的地址。copyout(pagetable, dstva, src, len) 会根据目标进程页表把用户虚拟地址转换到物理地址，再从内核缓冲复制过去。如果用户地址非法，返回失败。monstat 就是通过 copyout 把内核快照安全传给用户态。
```

---

### Q2：为什么 page fault 处理里先 lazy/COW，再 mmap？

**回答**：

```
因为 lazy allocation 和 COW 都是普通用户堆/进程内存语义，优先级更高；mmap 是文件映射区间，需要 VMA 命中才能回填。如果直接先走 mmap，可能误处理普通用户地址；如果只保留 lazy/COW，又会破坏 mmap。所以统一链路是：先 handle_user_page_fault()，失败再遍历 VMA，最后还失败就 kill 进程。
```

---

### Q3：COW 引用计数和 per-CPU freelist 怎么融合？

**回答**：

```
total 的 kalloc.c 同时保留了 per-CPU freelist 和 COW 引用计数。释放页时先拿 cow.lock 把引用计数减一，如果还有引用就直接返回，不进入 freelist；只有引用计数降到 0，才把页挂回当前 CPU 的 freelist。分配页时优先从当前 CPU freelist 取，取不到再偷其他 CPU 的页，并把 COW count 置 1。

这样既保留了 lock 实验降低分配锁竞争的能力，又保证 COW 共享页不会被提前释放。
```

---

### Q4：mmap dirty 修复的核心是什么？

**回答**：

```
问题是旧写回路径用用户虚拟地址直接 writei(user_src=1, va, ...)，在集成态下可能漏写或地址不稳定；同时 length / PGSIZE 向下取整会漏掉尾页。修复后从 PTE 取物理地址 pa = PTE2PA(*pte) + offset，用 writei(user_src=0, pa, ..., n) 写回，并且 n 支持尾页不足一页，unmap 页数用 PGROUNDUP(length)/PGSIZE。
```

---

### Q5：为什么 p->sz 之外还要统计 VMA？

**回答**：

```
xv6 的普通用户内存通常在低地址 [0, p->sz)，但 mmap 映射区在高地址，从 MAXVA 附近向下找空间，不属于 p->sz。如果只统计 p->sz，mmap 映射页完全看不到。所以进程页数要分两部分：普通地址空间 + 所有有效 VMA 区间。
```

---

### Q6：inode lock 计数为什么要防下溢？

**回答**：

```
inode_locks_held 是无符号计数。如果并发或异常路径导致多减一次，直接 -1 会变成一个巨大的 uint64，仪表盘显示会完全错误。所以递减时用 CAS 读旧值，如果旧值是 0 就直接返回，如果要减的值大于旧值就截断到旧值，保证不会下溢。
```

---

### Q7：为什么 buffer cache 统计在 lock 实验下要小心？

**回答**：

```
lock 实验里 bcache 可能从单全局链表改成哈希桶，每个桶有独立锁。统计 hit/miss 必须放在对应桶锁保护下的查找分支里，否则会和并发修改冲突。另外测试 bcachetest 关注锁竞争统计，不能用大量调试输出或额外全局锁把性能扰乱。
```

---

### Q8：trace 和 monitor syscall 统计有什么区别？

**回答**：

```
trace 是面向单个进程调试的，它根据 tracemask 打印某些 syscall 的返回值。monitor 的 syscall 统计是全局累计计数，面向系统观测，不打印每次调用，而是在 xv6top 里按差分做 TopN。trace 是事件日志，monitor 是聚合指标。
```

---

### Q9：为什么说 monitor 是低扰动？

**回答**：

```
第一，采集点只是递增计数或短时间扫描，不改变原逻辑分支。第二，重扫描只发生在用户调用 monstat 时，并且同 tick 有缓存。第三，展示层把速率计算放在用户态，不在内核里做复杂排序或格式化。第四，host GUI 不接管 QEMU 的交互输入，只读镜像日志。
```

---

### Q10：多实验集成最容易出错的地方是什么？

**回答**：

```
最容易出错的是共享热点文件：syscall.h/syscall.c 的编号和分发表，trap.c 的 page fault 和 timer 路径，kalloc.c 的分配/释放语义，vm.c 的 copyin/copyinstr，bio.c 的缓存实现，Makefile/conf/lab.mk 的构建目标。不同实验分支单独看都能过，但合起来会互相覆盖。

我的处理原则是保留能力并集，再通过条件宏和统一入口隔离边界。
```

---

## 七、你负责了哪些部分

### 标准回答

```
这个项目里我主要负责三部分。

第一是监控内核接口。我设计了 struct mon_snapshot，新增 SYS_monstat=29，打通 kernel/syscall.h/syscall.c/sysproc.c 和 user/usys.pl/user.h，并在 monitor.c 实现快照采集和 copyout。

第二是内核采集点。我在 trap、syscall、virtio、UART、bcache、log、inode、file table 等路径加计数，完成 CPU、缺页、磁盘、串口、缓存命中率、log commit、inode lock、active file、Top syscall 和进程表统计。

第三是展示和调试工程。我实现了 xv6top，后来又实现 xv6mond + mon_tcp_bridge.py + mon_gui.py + qemu-tcpmon，让监控窗口可以在主机侧独立显示，并解决了栈溢出、Top syscall 自激、终端刷屏、重复启动残留进程等问题。

如果讲 total 分支，我还参与了多实验能力集成，包括系统调用号统一、lazy/COW/mmap page fault 合并、kalloc 多能力融合、mmap dirty 写回、bcache/lock 回归收敛和跨 LAB 构建问题修复。
```

---

## 八、执行流话术

### 监控内核框架话术

```
监控内核部分就是"打点 + 聚合 + 导出"。打点分散在真实业务路径，比如 syscall、trap、磁盘、文件系统；聚合集中在 monitor.c 的全局 mon 和 monitor_collect()；导出通过 monstat 一次 copyout 到用户态。数据不是用户态猜的，而是内核路径真实累计的。
```

### xv6top 执行流话术

```
xv6top 启动后先调用一次 monstat 保存 prev_snap，然后循环 sleep(10)，再调用 monstat 得到 cur_snap。所有每秒指标都通过 cur-prev 得到，比如 CPU 百分比、PF/s、Disk KB/s、Top syscall。最后清屏重绘终端表格。
```

### TCP GUI 数据流话术

```
TCP GUI 数据流是：xv6 里的 xv6mond 调用 monstat，把摘要编码成 MON|k=v；为了不刷屏，用 APC 控制串隐藏输出；QEMU 把串口原始数据写到日志；host bridge 解析日志里的 MON| 并转发 TCP；GUI 订阅 TCP 并更新窗口。
```

### total 功能集成话术

```
util 分支主要是用户态工具，total 分支是把多个内核实验合成一份代码。关键不是简单 merge，而是处理冲突：系统调用号要统一；page fault 要同时兼容 lazy/COW 和 mmap；kalloc 要同时有 per-CPU freelist、COW 引用计数和 superpage；构建系统要能按 LAB 切换，避免对象文件和 fs.img 复用造成假失败。
```

---

## 九、可反问面试官的问题

```
1. 你们线上系统的监控指标更偏内核资源，还是业务链路？
2. 对低扰动监控，你们更关注采样开销、指标准确性，还是故障隔离？
3. 如果要把这个 xv6 监控器升级成生产级，你们会优先做独立数据通道、二进制协议，还是历史数据存储？
```

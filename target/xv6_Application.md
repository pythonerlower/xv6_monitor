# xv6 系统监控仪表盘与多实验集成项目源码解读

## 一、项目概述

### 0. 项目的背景需求，应用场景

这个项目基于 MIT 6.S081 的 xv6-riscv 内核完成。原始 xv6 能跑 shell、文件系统和用户程序，但缺少类似 Linux `top/iostat/free` 的运行期观测能力。开发和调试内核功能时，常见问题是“内核到底忙在哪里、页错误有没有增长、磁盘和缓存是否被打爆、哪个系统调用最频繁”只能靠零散 `printf` 或测试结果猜测。

本项目的应用场景是：在 QEMU 中运行 xv6 时，提供一个可以持续观察 **进程、内存、设备 I/O、文件系统、系统调用接口** 的系统监控仪表盘。它既可以在 xv6 内部以 `xv6top` 的形式显示，也可以通过 `xv6mond + host TCP bridge + GUI` 在主机侧独立显示，从而让 shell 继续执行测试命令。

同时，`total` 分支在 `util` 基础上集成了多个 xv6 实验能力：`syscall/traps/lazy-cow/pgtbl/fs/mmap/lock/thread` 等，使监控器不是观察一个空壳系统，而是观察一个已经具备系统调用扩展、信号定时、懒分配、写时复制、mmap、符号链接、并发内存分配、buffer cache 优化和用户级线程的综合内核。

### 1. 项目目标/功能

项目核心目标是把 xv6 内核中的关键状态以低侵入方式导出到用户态：

- 在内核关键路径打点：trap、syscall、virtio disk、UART、buffer cache、log、inode lock、file table。
- 用一个统一系统调用 `monstat(struct mon_snapshot *)` 导出完整快照，避免多个接口分别读取导致状态不一致。
- 用户态 `xv6top` 通过连续两次快照做差分，计算 CPU、缺页、磁盘、UART、log commit、Top syscall 等每秒指标。
- 用户态 `xv6mond` 输出机器可解析的 `MON|k=v|...` 协议，并用 APC 控制串隐藏，避免污染 shell。
- 主机侧 `mon_tcp_bridge.py` 从 QEMU 串口日志提取协议，广播到 TCP；`mon_gui.py` 连接 TCP 实时显示。
- 在 `total` 分支上保留多实验功能能力，并解决实验之间的系统调用号、page fault 路径、kalloc、bcache、构建目标等冲突。

它解决的核心问题是：给 xv6 增加一个“运行时观测闭环”。数据从内核真实路径产生，经聚合快照导出，由用户态/主机侧展示；调试时可以根据指标变化反推内核行为。

说得更直白一点：以前调 xv6 时，只能在内核里到处加 `printf`，看到的是零散日志；现在可以直接打开一个面板，看当前 CPU 忙不忙、内存用了多少、缺页有没有增加、磁盘和缓存有没有变化、哪个系统调用最频繁。也就是说，它把“猜内核状态”变成了“看指标变化”。

### 2. 执行命令

普通终端仪表盘使用方式：

```bash
make qemu

进入 xv6 shell 后执行：
xv6top

如果只想采样固定次数，可以带参数
xv6top 5


`xv6top` 采样结束会自动退出；如果没有指定次数，按 QEMU/xv6 当前交互习惯结束会话即可。
主机侧 GUI 监控使用方式：
make qemu-tcpmon


进入 xv6 shell 后启动后台采样器：
xv6mond -i 10 &


此时 GUI 通过 `127.0.0.1:7007` 接收数据，xv6 shell 仍然可以继续执行命令，例如：
find .
cat README
usertests
```

退出方式：
- `xv6mond` 是后台进程，通常随 xv6/QEMU 会话结束一起退出。
- 退出 QEMU 后，`qemu_tcpmon.sh` 会自动清理 bridge/GUI 进程。
- 如果只想不开 GUI，可以执行 `make qemu-tcpmon-nogui`。

## 二、项目功能框架（宏观视角）

### 1. 分层架构与代码地图

| 层级 | 作用 | 关键文件 |
| --- | --- | --- |
| 采集层 | 在内核业务路径中记录事件和计数 | `kernel/trap.c`、`kernel/syscall.c`、`kernel/virtio_disk.c`、`kernel/uart.c`、`kernel/bio.c`、`kernel/log.c`、`kernel/fs.c`、`kernel/file.c` |
| 聚合层 | 维护全局计数器、扫描进程/页表/file table、生成快照 | `kernel/monitor.c`、`kernel/monitor.h` |
| 内核接口层 | 新增系统调用号、内核入口、用户态桩函数 | `kernel/syscall.h`、`kernel/syscall.c`、`kernel/sysproc.c`、`user/usys.pl`、`user/user.h` |
| xv6 展示层 | 在 xv6 内部终端显示仪表盘或输出协议流 | `user/xv6top.c`、`user/xv6mond.c` |
| host 桥接层 | 从 QEMU 日志提取监控协议并转发 TCP | `tools/mon_tcp_bridge.py`、`tools/qemu_tcpmon.sh`、`Makefile` |
| host GUI 层 | 订阅 TCP 指标并显示 | `tools/mon_gui.py` |
| total 功能底座 | 多实验能力集成与冲突收敛 | `kernel/kalloc.c`、`kernel/trap.c`、`kernel/vm.c`、`kernel/sysfile.c`、`kernel/fs.h`、`kernel/bio.c`、`notxv6/ph.c`、`notxv6/barrier.c` |

### 2. 核心机制

- **统一快照机制**：`struct mon_snapshot` 同时包含全局 ticks、内存、设备、文件、系统调用和进程列表，用户态只需要一次 `monstat`。
- **低侵入计数打点**：打点放在已有路径的关键位置，例如 `virtio_disk_rw()` 已拿到请求类型后递增磁盘读写计数，不改变原始 I/O 控制流。
- **同 tick 缓存节流**：`monitor_collect()` 在同一个 `ticks` 内复用 `mon_cache.snap`，防止恶意高频 `monstat` 反复扫描 `NPROC` 和页表。
- **原子计数与饱和递减**：多数计数使用 `__sync_fetch_and_add`；`inode_locks_held` 递减使用 CAS 并在 0 处饱和，避免无符号下溢。
- **大对象去栈化**：`struct mon_snapshot` 大约超过 4KB，内核侧通过 `monitor_copyout_snapshot()` 使用静态缓冲，用户态 `xv6top/xv6mond` 使用文件级静态变量，避免内核栈/用户栈溢出。
- **差分容错**：用户态用 `delta_u64(cur, prev)` 处理计数器反向跳变，显示层不会出现负速率。
- **APC 隐藏协议**：`xv6mond` 把 `MON|...` 包在 `ESC _ ... ESC \` 中，终端不显示，host bridge 仍能从原始串口日志解析。
- **total 多功能融合**：在 `util` 只包含基础用户程序的基础上，`total` 增加 trace/sysinfo/sigalarm/symlink/mmap/munmap、lazy+COW、superpage、copyin 统计、并发 allocator、bcache 优化、用户级线程等能力。

### 3. 性能面板

`xv6top` 终端面板展示的是完整快照视图，主要包括：

| 面板区域 | 指标 | 来源/口径 |
| --- | --- | --- |
| CPU | `CPU busy%`、`Sys%`、`User%` | `user_ticks/kernel_ticks/idle_ticks` 两帧差分 |
| Memory | `mem_used`、`mem_total`、`mem_free`、`mem_pct` | `PHYSTOP - end`、`getfreemem()`、差值计算 |
| Page Fault | `PF/s` | `page_faults` 两帧差分 |
| Device I/O | `Disk KB/s`、`disk read req/s`、`disk write req/s` | `virtio_disk_rw()` 中读写请求计数差分 |
| UART | `UART Int/s` | `uartintr()` 中断次数差分 |
| Buffer Cache | `Cache Hit%`、`bcache_hits`、`bcache_requests` | `bget()` hit/miss 统计 |
| File System | `inode_locks_held`、`active_files`、`log_commits/s` | `ilock/iunlock`、`fileactivecount()`、`commit()` |
| Interface | `Top syscalls` | `syscall_counts[]` 差分排序，并跳过 `SYS_monstat` |
| Process | `pid/state/name/pages/mmaps/read_calls/write_calls` | 扫描 `proc[]`、页表、VMA 和进程级 read/write 计数 |

`xv6mond + GUI` 展示的是摘要视图，字段更少但适合主机侧独立窗口实时看：

```text
tick, cpu_busy, cpu_sys, cpu_user,
mem_used_kb, mem_total_kb, mem_pct,
pf_s, disk_kbs, disk_r, disk_w, uart_s,
cache_hit_pct, inode_locks, files, log_commits_s, proc
```

注意：GUI 摘要面板不展示完整进程表和 Top syscall；这两类详细信息在 `xv6top` 终端面板里展示。

## 三、具象化反馈总结

下面按“应用场景 + 触发条件 + 最终反馈”总结主要结果。

| 应用场景 | 触发条件 | 最终反馈 |
| --- | --- | --- |
| xv6 内部查看仪表盘 | 在 shell 中运行 `xv6top` | 终端每秒清屏刷新，显示 CPU、内存、设备、文件、Top syscall 和进程表 |
| 主机 GUI 独立监控 | `make qemu-tcpmon` 后在 xv6 shell 执行 `xv6mond -i 10 &` | GUI 连接 `127.0.0.1:7007` 后实时更新，shell 不显示 `MON|` 行 |
| 业务进程频繁调用 read/write | 用户程序执行 `cat/find/usertests` 等 | `syscall_counts[]` 增长，进程行的 `READ/WRITE` 列增长，Top syscall 发生变化 |
| mmap 文件访问发生缺页 | 访问尚未回填的 mmap 地址 | `trap.c` 中 page fault 计数增长，VMA 回填文件页，进程 pages/mmaps 变化 |
| lazy/COW 页错误 | sbrk 后首次访问或 fork 后写共享页 | 先走 `handle_user_page_fault()`；成功则进程继续运行，失败再尝试 mmap 回填 |
| 访问非法地址 | page fault 不属于 lazy/COW，也不命中任何 VMA | `p->killed=1`，用户进程退出 |
| 磁盘读写变多 | 文件系统读写、执行 `stressfs/find/usertests` | `disk_read_reqs/disk_write_reqs` 差分增加，`Disk KB/s` 上升 |
| buffer cache 命中 | `bread` 请求已经在 bcache 中 | `bcache_hits` 和 `bcache_requests` 增长，Cache Hit 率上升 |
| 文件系统事务提交 | log 有待提交 block，执行 `commit()` | `log_commits` 增长，仪表盘显示 `log commits/s` |
| inode 锁被持有 | `ilock()` 成功后到 `iunlock()` 前 | `inode_locks_held` 增加，释放后减少 |
| 高频调用 monstat | 用户程序循环调用 `monstat` | 同一 tick 内复用缓存，降低重复扫描开销 |
| host 侧桥/GUI 异常退出后重启 | 强退或重复执行 `make qemu-tcpmon` | 脚本通过 `flock + pidfile + cleanup` 清理残留，避免重复窗口和端口占用 |

## 四、子项目调用

### 1. xv6top 调用流程

```text
┌──────────────────────────────────────────────────────────────┐
│ xv6 shell                                                     │
│                                                              │
│ 用户输入：xv6top                                              │
│ 目标：在 xv6 当前终端显示实时系统仪表盘                       │
└───────────────────────────────┬──────────────────────────────┘
                                │
                                ▼
┌──────────────────────────────────────────────────────────────┐
│ user/xv6top.c                                                 │
│                                                              │
│ 1. monstat(&prev_snap) 保存上一帧快照                         │
│ 2. sleep(10) 等待一个刷新窗口                                 │
│ 3. monstat(&cur_snap) 获取当前快照                            │
│ 4. delta(cur, prev) 计算 CPU/PF/s/Disk/Top syscall            │
│ 5. 清屏并重绘终端仪表盘                                      │
└───────────────────────────────┬──────────────────────────────┘
                                │  monstat(struct mon_snapshot *)
                                ▼
┌──────────────────────────────────────────────────────────────┐
│ kernel/sysproc.c::sys_monstat                                 │
│                                                              │
│ 1. argaddr(0, &useraddr) 取用户态快照地址                     │
│ 2. 调用 monitor_copyout_snapshot()                            │
│ 3. 失败返回 -1，成功返回 0                                   │
└───────────────────────────────┬──────────────────────────────┘
                                │
                                ▼
┌──────────────────────────────────────────────────────────────┐
│ kernel/monitor.c::monitor_copyout_snapshot                    │
│                                                              │
│ 1. 获取 mon_userbuf.lock                                      │
│ 2. 使用静态缓冲 mon_userbuf.snap，避免大结构体压内核栈        │
│ 3. copyout 到用户态传入地址                                  │
└───────────────────────────────┬──────────────────────────────┘
                                │
                                ▼
┌──────────────────────────────────────────────────────────────┐
│ kernel/monitor.c::monitor_collect                             │
│                                                              │
│ 1. 同 tick 命中 mon_cache 时直接复用快照                      │
│ 2. 读取 CPU/page fault/disk/uart/bcache/syscall 全局计数      │
│ 3. 扫描 proc[NPROC]、页表、VMA，填充进程列表                  │
│ 4. 扫描 file table，填充 active_files                         │
└───────────────────────────────┬──────────────────────────────┘
                                │
                                ▼
┌──────────────────────────────────────────────────────────────┐
│ struct mon_snapshot 返回用户态                                │
│                                                              │
│ xv6top 用前后两帧快照做差分，形成可读的终端监控界面           │
└──────────────────────────────────────────────────────────────┘
```

### 2. TCP GUI 调用流程

```text
┌──────────────────────────────────────────────────────────────┐
│ Host 终端                                                     │
│                                                              │
│ make qemu-tcpmon                                              │
│ 目标：保持 xv6 shell 可交互，同时在主机侧显示 GUI 监控窗口     │
└───────────────────────────────┬──────────────────────────────┘
                                │
                                ▼
┌──────────────────────────────────────────────────────────────┐
│ tools/qemu_tcpmon.sh                                          │
│                                                              │
│ 1. flock 防止重复启动                                         │
│ 2. 清理残留 bridge/gui pid                                    │
│ 3. 启动 mon_tcp_bridge.py                                     │
│ 4. 可选启动 mon_gui.py                                        │
│ 5. QEMU 仍直连当前终端，保证输入稳定                          │
└───────────────┬───────────────────────────────┬──────────────┘
                │                               │
                ▼                               ▼
┌──────────────────────────────┐   ┌───────────────────────────┐
│ QEMU + xv6 shell              │   │ tools/mon_tcp_bridge.py    │
│                              │   │                           │
│ 1. 用户进入 xv6 shell         │   │ 1. 监听 qemu-console.log   │
│ 2. 手工运行 xv6mond -i 10 &   │   │ 2. 解析 MON| 协议          │
│ 3. shell 继续执行 find/test   │   │ 3. 广播到 TCP 7007         │
└───────────────┬──────────────┘   └────────────┬──────────────┘
                │                               ▲
                ▼                               │
┌──────────────────────────────┐                │
│ user/xv6mond.c                │                │
│                              │                │
│ 1. 周期调用 monstat           │                │
│ 2. 计算 CPU/内存/磁盘等摘要   │                │
│ 3. 输出 APC 隐藏控制串        │                │
│    ESC _ MON|k=v ... ESC \    │                │
└───────────────┬──────────────┘                │
                │                               │
                ▼                               │
┌──────────────────────────────┐                │
│ target/monitor/qemu-console.log│──────────────┘
│                              │
│ QEMU 串口原始流镜像文件       │
│ shell 不显示 MON 行，但日志保留原始 payload    │
└──────────────────────────────┘
                                │
                                ▼
┌──────────────────────────────────────────────────────────────┐
│ tools/mon_gui.py                                              │
│                                                              │
│ 1. 连接 127.0.0.1:7007                                        │
│ 2. parse_mon() 解析 k=v 字段                                  │
│ 3. 刷新 CPU/Mem/PF/Disk/UART/Cache/File/Proc 指标             │
└──────────────────────────────────────────────────────────────┘
```

### 3. 内核采集触发流程

```text
┌──────────────────────────────────────────────────────────────┐
│ 内核真实业务路径                                               │
│                                                              │
│ trap.c          : timer interrupt / page fault                │
│ syscall.c       : syscall dispatch                            │
│ virtio_disk.c   : virtio_disk_rw(read/write)                  │
│ uart.c          : uartintr                                    │
│ bio.c           : bget hit/miss                               │
│ log.c           : commit                                      │
│ fs.c            : ilock / iunlock                             │
│ file.c          : fileactivecount                             │
└───────────────────────────────┬──────────────────────────────┘
                                │
                                │ 只在关键路径末端做计数，不改变原控制流
                                ▼
┌──────────────────────────────────────────────────────────────┐
│ kernel/monitor.c: 全局监控聚合体 mon                           │
│                                                              │
│ monitor_tick_user/kernel/idle()                               │
│ monitor_page_fault()                                          │
│ monitor_syscall() + monitor_proc_rw()                         │
│ monitor_disk_rw() + monitor_uart_intr()                       │
│ monitor_bcache_lookup() + monitor_log_commit()                │
│ monitor_inode_lock_delta()                                    │
└───────────────────────────────┬──────────────────────────────┘
                                │
                                ▼
┌──────────────────────────────────────────────────────────────┐
│ monitor_collect(struct mon_snapshot *snap)                    │
│                                                              │
│ 1. 读取 mon 中的累计计数                                      │
│ 2. 扫描 proc、页表、VMA                                       │
│ 3. 扫描 file table                                            │
│ 4. 生成统一快照 struct mon_snapshot                           │
└───────────────────────────────┬──────────────────────────────┘
                                │
                                ▼
┌──────────────────────────────────────────────────────────────┐
│ 用户态消费路径                                                 │
│                                                              │
│ xv6top  : 终端全量仪表盘                                      │
│ xv6mond : 输出 MON|k=v 摘要协议                               │
│ GUI     : host 侧 TCP 订阅并刷新窗口                          │
└──────────────────────────────────────────────────────────────┘
```

## 五、核心执行流与数据流

### 1. 核心数据结构

单个进程的观测条目：

```c
struct mon_proc_entry {
  int pid;                       // 进程 PID
  int state;                     // 进程状态
  char name[MON_PROC_NAME_LEN];  // 进程名
  uint64 pages;                  // 当前已映射的用户页数量
  int mmaps;                     // 当前有效 VMA 数量
  uint64 read_calls;             // 当前进程 read 调用累计次数
  uint64 write_calls;            // 当前进程 write 调用累计次数
};
```

内核向用户态导出的完整快照：

```c
struct mon_snapshot {
  uint64 total_ticks;            // 总 tick 计数
  uint64 user_ticks;             // 用户态 tick 计数
  uint64 kernel_ticks;           // 内核态 tick 计数
  uint64 idle_ticks;             // 空闲 tick 计数
  uint64 page_faults;            // page fault 累计次数
  uint64 mem_total;              // 可统计物理内存总量
  uint64 mem_used;               // 已用物理内存
  uint64 mem_free;               // 空闲物理内存
  uint64 disk_read_reqs;         // virtio 磁盘读请求累计数
  uint64 disk_write_reqs;        // virtio 磁盘写请求累计数
  uint64 uart_intrs;             // UART 中断累计数
  uint64 bcache_requests;        // bcache 查询累计数
  uint64 bcache_hits;            // bcache 命中累计数
  uint64 bcache_misses;          // bcache 未命中累计数
  uint64 log_commits;            // 文件系统 log commit 累计数
  uint64 inode_locks_held;       // 当前 inode sleep lock 持有数
  uint64 active_files;           // 当前 ref>0 的 file 对象数量
  uint64 syscall_counts[64];     // 各系统调用累计次数
  int proc_count;                // 当前快照中的进程条目数
  struct mon_proc_entry procs[NPROC]; // 进程观测列表
};
```

### 2. 核心执行流：userspace/kernelspace 闭环

```text
┌────────────────────────────── userspace ──────────────────────────────┐
│ xv6top / xv6mond                                                       │
│                                                                       │
│ 1. 准备 struct mon_snapshot 用户态缓冲                                 │
│ 2. 调用 monstat(&snapshot)                                             │
│ 3. xv6top：用 prev/cur 两帧快照做差分并重绘终端                        │
│ 4. xv6mond：把差分摘要编码成 MON|k=v 协议                              │
└───────────────────────────────┬───────────────────────────────────────┘
                                │ ecall: SYS_monstat
                                ▼
┌────────────────────────────── kernelspace ────────────────────────────┐
│ sys_monstat                                                            │
│                                                                       │
│ 1. argaddr 读取用户态快照地址                                          │
│ 2. 调用 monitor_copyout_snapshot                                       │
│ 3. 失败返回 -1，成功返回 0                                             │
└───────────────────────────────┬───────────────────────────────────────┘
                                │
                                ▼
┌────────────────────────────── kernelspace ────────────────────────────┐
│ monitor_copyout_snapshot                                               │
│                                                                       │
│ 1. 获取 mon_userbuf.lock                                               │
│ 2. 用静态 mon_userbuf.snap 承载大快照，避免内核栈溢出                  │
│ 3. 调用 monitor_collect 填充快照                                       │
│ 4. copyout 到用户态缓冲                                                │
└───────────────────────────────┬───────────────────────────────────────┘
                                │
                                ▼
┌────────────────────────────── kernelspace ────────────────────────────┐
│ monitor_collect                                                        │
│                                                                       │
│ 1. 同一 tick 命中缓存则直接复用 mon_cache.snap                         │
│ 2. 未命中时读取 mon 全局累计计数                                       │
│ 3. 调用 getfreemem / fileactivecount                                   │
│ 4. 扫描 proc[NPROC]、页表和 VMA                                        │
│ 5. 生成完整 struct mon_snapshot                                        │
└───────────────────────────────┬───────────────────────────────────────┘
                                │ copyout 后返回 userspace
                                ▼
┌────────────────────────────── userspace ──────────────────────────────┐
│ 展示层                                                                 │
│                                                                       │
│ xv6top  : 完整终端仪表盘 + 进程表 + Top syscall                       │
│ xv6mond : 输出 GUI 使用的摘要字段                                      │
└───────────────────────────────────────────────────────────────────────┘
```

### 3. 数据流：真实统计指标全量闭环

下面只写当前代码确实采集或计算的指标，不额外虚构未实现的性能数据。

```text
┌────────────────────────────── kernelspace ────────────────────────────┐
│ 运行时打点进入 mon 全局累计计数                                        │
│                                                                       │
│ trap.c                                                                  │
│   monitor_tick_user()      -> user_ticks / total_ticks                 │
│   monitor_tick_kernel()    -> kernel_ticks / total_ticks               │
│   monitor_tick_idle()      -> idle_ticks / total_ticks                 │
│   monitor_page_fault()     -> page_faults                              │
│                                                                       │
│ syscall.c                                                               │
│   monitor_syscall(num)     -> syscall_counts[num]                      │
│   monitor_proc_rw(read)    -> proc.mon_read_calls                      │
│   monitor_proc_rw(write)   -> proc.mon_write_calls                     │
│                                                                       │
│ virtio_disk.c / uart.c                                                  │
│   monitor_disk_rw(0)       -> disk_read_reqs                           │
│   monitor_disk_rw(1)       -> disk_write_reqs                          │
│   monitor_uart_intr()      -> uart_intrs                               │
│                                                                       │
│ bio.c / log.c / fs.c                                                    │
│   monitor_bcache_lookup(1) -> bcache_requests + bcache_hits            │
│   monitor_bcache_lookup(0) -> bcache_requests + bcache_misses          │
│   monitor_log_commit()     -> log_commits                              │
│   monitor_inode_lock_delta -> inode_locks_held                         │
└───────────────────────────────┬───────────────────────────────────────┘
                                │
                                ▼
┌────────────────────────────── kernelspace ────────────────────────────┐
│ monitor_collect 现场扫描/计算字段                                      │
│                                                                       │
│ 内存字段：                                                             │
│   mem_total = PHYSTOP - PGROUNDUP(end)                                 │
│   mem_free  = getfreemem()                                             │
│   mem_used  = mem_total - mem_free                                     │
│                                                                       │
│ 文件字段：                                                             │
│   active_files = fileactivecount()                                     │
│                                                                       │
│ 进程字段：                                                             │
│   proc_count                                                          │
│   procs[].pid / state / name                                           │
│   procs[].pages  = 页表 walk 统计有效叶子 PTE                          │
│   procs[].mmaps  = 有效 VMA 数量                                       │
│   procs[].read_calls / write_calls                                     │
└───────────────────────────────┬───────────────────────────────────────┘
                                │
                                ▼
┌────────────────────────────── userspace ──────────────────────────────┐
│ xv6top 根据两帧 mon_snapshot 做显示层计算                              │
│                                                                       │
│ CPU:        busy/user/sys/idle 百分比来自 tick 差分                    │
│ Memory:     mem_used / mem_total / mem_free                            │
│ PF/s:       page_faults 差分                                           │
│ Disk:       disk_read_reqs / disk_write_reqs 差分，KB/s = 请求数*BSIZE │
│ UART:       uart_intrs 差分                                            │
│ Cache:      bcache_hits / bcache_requests                              │
│ FS:         inode_locks_held / active_files / log_commits 差分         │
│ Interface:  syscall_counts 差分排序，跳过 SYS_monstat                  │
│ Process:    pid/state/name/pages/mmaps/read_calls/write_calls          │
└───────────────────────────────┬───────────────────────────────────────┘
                                │
                                ▼
┌────────────────────────────── hostspace ──────────────────────────────┐
│ GUI 摘要通道                                                           │
│                                                                       │
│ xv6mond 输出字段：                                                     │
│   tick, cpu_busy, cpu_sys, cpu_user                                    │
│   mem_used_kb, mem_total_kb, mem_pct                                   │
│   pf_s, disk_kbs, disk_r, disk_w, uart_s                               │
│   cache_hit_pct, inode_locks, files, log_commits_s, proc               │
│                                                                       │
│ 注意：GUI 通道显示的是 xv6mond 摘要字段；完整进程表和 Top syscall       │
│      在 xv6top 终端仪表盘里展示。                                      │
└───────────────────────────────────────────────────────────────────────┘
```

## 六、细致项目复盘闭环（微观源码级，最核心部分）

### 1. 统一系统调用入口：monstat

```c
// 给监控快照分配一个新的系统调用号。
#define SYS_monstat 29
```

```c
static uint64 (*syscalls[])(void) = {
  ......
  [SYS_munmap]  sys_munmap,   // mmap 释放接口
  [SYS_monstat] sys_monstat,  // 监控快照导出接口
};
```

```c
uint64
sys_monstat(void)
{
  uint64 useraddr;  // 用户态传入的 struct mon_snapshot * 地址

  // 从系统调用参数中取用户态地址；地址取不到直接失败。
  if(argaddr(0, &useraddr) < 0)
    return -1;

  // 在内核中生成快照，并安全 copyout 到用户页表。
  if(monitor_copyout_snapshot(myproc()->pagetable, useraddr) < 0)
    return -1;

  return 0;
}
```

目标：给用户态提供一个统一观测入口。<br>
做法：只接收一个用户态指针，通过 `monitor_copyout_snapshot()` 生成快照并 `copyout`。<br>
判定：参数地址非法或 copyout 失败返回 `-1`，不 panic。<br>
含义：监控接口失败不会影响内核主业务路径。<br>

### 2. 快照生成与缓存节流

```c
void
monitor_collect(struct mon_snapshot *snap)
{
  uint64 now_ticks;

  // 防御空指针，避免监控路径自己触发内核异常。
  if(snap == 0)
    return;

  // 用 xv6 全局 ticks 判断当前采样窗口。
  acquire(&tickslock);
  now_ticks = ticks;
  release(&tickslock);

  // 同一个 tick 内复用上一次快照，避免高频 monstat 重复扫描。
  acquire(&mon_cache.lock);
  if(mon_cache.valid && mon_cache.tick_cached == now_ticks){
    memmove(snap, &mon_cache.snap, sizeof(*snap));
    release(&mon_cache.lock);
    return;
  }
  release(&mon_cache.lock);

  // 缓存未命中才重新采集完整快照。
  memset(snap, 0, sizeof(*snap));
  ......
}
```

目标：收集所有监控指标。<br>
做法：先看当前 tick 是否已有缓存；命中则直接复制，未命中再扫描。<br>
判定：同一 tick 内多次调用不会重复扫描进程和页表。<br>
含义：这是防止高频 `monstat` 放大开销的关键保护。<br>

```c
int
monitor_copyout_snapshot(pagetable_t pagetable, uint64 useraddr)
{
  int ret;

  // mon_snapshot 体积较大，放到静态缓冲中，避免压爆 4KB 内核栈。
  acquire(&mon_userbuf.lock);
  monitor_collect(&mon_userbuf.snap);

  // 把内核快照复制到调用进程的用户地址空间。
  ret = copyout(pagetable, useraddr,
                (char *)&mon_userbuf.snap,
                sizeof(mon_userbuf.snap));
  release(&mon_userbuf.lock);

  if(ret < 0)
    return -1;
  return 0;
}
```

目标：避免 `struct mon_snapshot` 大对象压垮内核栈。<br>
做法：使用带锁静态缓冲 `mon_userbuf.snap`，再 copyout 到用户地址。<br>
判定：修复后运行 `xv6top` 不再出现 `scause=0xf panic: kerneltrap`。<br>
含义：内核每个进程的 kernel stack 只有一页，大结构体不能随意放栈上。<br>

### 3. 进程与内存统计

```c
static uint64
safe_end_addr(uint64 start, int length)
{
  // VMA 长度异常时，不扩大扫描范围。
  if(length <= 0)
    return start;

  uint64 len = (uint64)length;

  // 起点已经越过用户地址上限，直接返回。
  if(start >= MAXVA)
    return start;

  // 防止 start + len 溢出；超出 MAXVA 时截断到 MAXVA。
  if(len > MAXVA - start)
    return MAXVA;

  return start + len;
}
```

目标：安全计算 VMA 结束地址。<br>
做法：处理 `length<=0`、`start>=MAXVA`、`start+length` 溢出。<br>
含义：监控代码不能因为异常 VMA 破坏内核稳定性。<br>

```c
static uint64
count_mapped_pages_range(pagetable_t pagetable, uint64 start, uint64 end_va)
{
  ......
  for(uint64 va = first; va < last; va += PGSIZE){
    // walk 只查页表，不创建新页表页。
    pte_t *pte = walk(pagetable, va, 0);
    if(pte == 0)
      continue;

    // 无效 PTE 不算已映射页。
    if((*pte & PTE_V) == 0)
      continue;

    // 非叶子 PTE 不代表真实用户物理页。
    if(PTE_FLAGS(*pte) == PTE_V)
      continue;

    pages++;
  }
  return pages;
}
```

目标：统计某段虚拟地址范围内已经实际映射的物理页。<br>
做法：逐页 `walk()`，只统计有效叶子 PTE。<br>
含义：兼容 lazy allocation、COW、mmap。没有实际分配的懒页不会被误算成已用页。<br>

```c
for(int i = 0; i < NPROC && out_i < MON_MAX_PROCS; i++){
  struct proc *p = &proc[i];

  // 读取进程状态和页表字段时持有进程锁。
  acquire(&p->lock);
  if(p->state == UNUSED){
    release(&p->lock);
    continue;
  }

  // 普通用户地址空间：[0, p->sz)。
  uint64 pages = count_mapped_pages_range(p->pagetable, 0, p->sz);
  int mmaps = 0;

  // mmap 区域不属于 p->sz，需要单独按 VMA 统计。
  for(int vi = 0; vi < N_VMA; vi++){
    if(!p->vmas[vi].valid)
      continue;
    mmaps++;
    uint64 vma_end = safe_end_addr(p->vmas[vi].addr,
                                   p->vmas[vi].length);
    pages += count_mapped_pages_range(p->pagetable,
                                      p->vmas[vi].addr,
                                      vma_end);
  }
  ......
}
```

目标：导出进程列表。<br>
做法：持有 `p->lock` 读取进程状态、pid、name、vma 和监控字段。<br>
含义：进程表展示的数据不是手工维护的缓存，而是按当前内核状态生成。<br>

### 4. CPU、缺页与系统调用采集

```c
else if(r_scause() == 13 || r_scause() == 15) {
  // scause 13/15 分别对应 load/store page fault。
  monitor_page_fault();
  uint64 va = r_stval();
  int write = (r_scause() == 15);

  // 先交给 lazy allocation / COW 统一页错误处理。
  if(handle_user_page_fault(p->pagetable, va, write, p->sz) < 0){
    // lazy/COW 处理不了时，再尝试 mmap VMA 文件页回填。
    ......
  }
}
```

目标：统计 page fault，同时保持 total 分支的 lazy/COW/mmap 统一处理。<br>
做法：先计数，再走 `handle_user_page_fault()`；失败后尝试 VMA 文件页回填。<br>
含义：lazy/COW 优先，mmap 兜底，非法地址最后 kill 进程。<br>

```c
if(which_dev == 2)
{
  // 用户态运行期间发生 timer interrupt，记为 user tick。
  monitor_tick_user();
  ......
}

if(which_dev == 2){
  struct proc *p = myproc();
  if(p != 0 && p->state == RUNNING){
    // 内核态仍有运行进程，记为 kernel tick。
    monitor_tick_kernel();
    yield();
  } else {
    // 没有运行进程，记为空闲 tick。
    monitor_tick_idle();
  }
}
```

目标：区分 user/kernel/idle tick。<br>
做法：用户态 trap 返回前记 user tick；kernel trap 中按当前是否有运行进程区分 kernel/idle。<br>
含义：CPU 利用率来自时钟中断窗口，而不是凭空估算。<br>

```c
void
syscall(void)
{
  int num;
  struct proc *p = myproc();

  // a7 保存用户态请求的系统调用号。
  num = p->trapframe->a7;
  if(num > 0 && num < NELEM(syscalls) && syscalls[num]) {
    // 先执行真实系统调用，返回值写回 a0。
    p->trapframe->a0 = syscalls[num]();

    // 全局 syscall 热点计数。
    monitor_syscall(num);

    // 进程表额外展示 read/write 调用次数。
    if(num == SYS_read)
      monitor_proc_rw(p, 0);
    else if(num == SYS_write)
      monitor_proc_rw(p, 1);
    ......
  }
}
```

目标：统计全局 syscall 热点，同时给进程表提供 read/write 指标。<br>
做法：系统调用执行后递增全局计数；read/write 额外写入当前 `proc` 字段。<br>
含义：全局 Top syscall 和进程级 I/O 行为使用双轨统计，互不替代。<br>

### 5. 设备、文件系统与锁状态采集

```c
void
virtio_disk_rw(struct buf *b, int write)
{
  uint64 sector = b->blockno * (BSIZE / 512);

  acquire(&disk.vdisk_lock);

  // write 为 1 表示写请求，为 0 表示读请求。
  monitor_disk_rw(write);
  ......
}
```

目标：统计 virtio 磁盘读写请求。<br>
做法：在请求进入 virtqueue 前计数。<br>
含义：后续用户态可以用差分估算磁盘吞吐。<br>

```c
void
uartintr(void)
{
  // 每进入一次 UART 中断处理，记录一次串口中断。
  monitor_uart_intr();

  // 原有逻辑继续读取输入字符并交给 console。
  while(1){
    int c = uartgetc();
    if(c == -1)
      break;
    consoleintr(c);
  }
}
```

目标：统计终端硬件中断。<br>
做法：UART 中断入口处递增计数。<br>
含义：输入/输出活跃时可在监控面板看到串口事件变化。<br>

```c
if(b->dev == dev && b->blockno == blockno){
  // 找到目标块，说明 buffer cache 命中。
  monitor_bcache_lookup(1);
  b->refcnt++;
  ......
}

// 遍历后没有找到目标块，说明本次查询未命中。
monitor_bcache_lookup(0);
```

目标：统计 buffer cache hit/miss。<br>
做法：在 `bget()` 查找已有缓存块成功时记 hit，查找失败准备回收 buffer 前记 miss。<br>
含义：缓存命中率来自 bcache 的真实查找路径。<br>

```c
static void
commit()
{
  if (log.lh.n > 0) {
    // 只有存在待提交 block 时，才算一次真实 log commit。
    monitor_log_commit();
    write_log();
    write_head();
    install_trans(0);
    log.lh.n = 0;
    write_head();
  }
}
```

目标：统计文件系统日志事务提交。<br>
做法：只有 `log.lh.n > 0` 真实提交时才计数。<br>
含义：避免把空 commit 误报为磁盘事务。<br>

```c
void
ilock(struct inode *ip)
{
  ......
  acquiresleep(&ip->lock);

  // inode sleep lock 已被当前路径持有。
  monitor_inode_lock_delta(1);
  ......
}

void
iunlock(struct inode *ip)
{
  ......
  // 释放前先减少持有计数，保持面板显示当前锁数量。
  monitor_inode_lock_delta(-1);
  releasesleep(&ip->lock);
}
```

目标：观测当前 inode sleep lock 持有数量。<br>
做法：加锁成功后 +1，释放前 -1。<br>
含义：可以在文件系统压力下观察 inode 锁活跃程度。<br>

```c
uint64
fileactivecount(void)
{
  uint64 n = 0;

  // ftable 是共享资源，扫描时持有 ftable.lock。
  acquire(&ftable.lock);
  for(struct file *f = ftable.file; f < ftable.file + NFILE; f++){
    if(f->ref > 0)
      n++;
  }
  release(&ftable.lock);

  return n;
}
```

目标：统计当前活跃文件对象。<br>
做法：持有 `ftable.lock` 扫描 `ref > 0` 的 file。<br>
含义：与 inode lock 一起构成文件系统资源状态。<br>

### 6. xv6top 展示与自激过滤

```c
static uint64
delta_u64(uint64 cur, uint64 prev)
{
  // 正常情况返回窗口内增量。
  if(cur >= prev)
    return cur - prev;

  // 如果计数器回退或异常重置，显示层按 0 处理。
  return 0;
}
```

目标：安全计算差分。<br>
做法：计数器反向跳变时返回 0。<br>
含义：显示层不把异常回绕展示为负速率。<br>

```c
// 快照结构体较大，放在 BSS，而不是放在用户栈。
static struct mon_snapshot prev_snap;
static struct mon_snapshot cur_snap;
```

目标：避免在用户栈放置两份大快照。<br>
做法：使用 BSS 静态对象。<br>
含义：与内核侧去栈化一起修复 `xv6top` 启动崩溃。<br>

```c
for(int i = 1; i < MON_MAX_SYSCALLS; i++){
  // monstat 是监控程序自己的采样调用，不参与 Top syscall 排名。
  if(i == SYS_monstat)
    continue;

  // 使用两帧快照差分，得到当前刷新窗口内的调用次数。
  uint64 d = delta_u64(cur_snap.syscall_counts[i],
                       prev_snap.syscall_counts[i]);
  ......
}
```

目标：防止监控程序自己的 `monstat` 调用占据 Top syscall。<br>
做法：排序时跳过 `SYS_monstat`。<br>
含义：Top syscall 展示的是业务负载，而不是监控器自激。<br>

### 7. xv6mond、TCP bridge 与 GUI

```c
// 通过 APC 控制串承载 MON 协议，终端不直接显示这行内容。
printf("\033_MON|tick=%d|cpu_busy=%d|cpu_sys=%d|cpu_user=%d|"
       "mem_used_kb=%d|mem_total_kb=%d|mem_pct=%d|pf_s=%d|"
       "disk_kbs=%d|disk_r=%d|disk_w=%d|uart_s=%d|"
       "cache_hit_pct=%d|inode_locks=%d|files=%d|"
       "log_commits_s=%d|proc=%d\033\\",
       ......);
```

目标：输出机器可解析指标，同时不刷屏。<br>
做法：把 `MON|` 协议放进 APC 控制串。<br>
含义：同一 UART 物理通道上实现“shell 可交互、监控数据可被 host 提取”的逻辑分流。<br>

```python
class MonExtractor:
    # 支持两种输入：
    # 1. 调试期普通文本行：MON|...\n
    # 2. 最终隐藏控制串：ESC _ MON|... ESC \
    def feed(self, chunk_bytes):
        ......
```

目标：从串口日志中稳健提取监控协议。<br>
做法：同时支持普通文本行和 APC 控制串；APC 模式读到 `ESC \` 时输出 payload。<br>
含义：保留调试阶段的明文协议兼容，同时支持最终隐藏协议。<br>

```bash
# 使用固定锁文件占用 fd 9，实现 qemu-tcpmon 单实例保护。
exec 9>"$LOCK_FILE"

# 如果锁已被其他进程持有，说明已有监控会话在运行，直接退出。
if ! flock -n 9; then
  echo "[tcpmon] another qemu-tcpmon session is running; stop it first." >&2
  exit 1
fi
```

目标：防止重复启动多个 bridge/GUI/QEMU。<br>
做法：使用 `flock` 单实例锁，并结合 pidfile 清理残留。<br>
含义：解决强退后重复窗口、端口占用、旧进程写锁等工程问题。<br>

### 8. total 相对 util 的功能改进

`util` 分支主要完成用户态工具，例如 `sleep/pingpong/primes/find/xargs`。`total` 分支则在此基础上扩展成综合内核：

- 系统调用扩展：`trace=22`、`sysinfo=23`、`sigalarm=24`、`sigreturn=25`、`symlink=26`、`mmap=27`、`munmap=28`，monitor 分支继续新增 `monstat=29`。
- trap 能力：支持 `sigalarm/sigreturn` 定时回调，page fault 统一处理 lazy/COW/mmap。
- 内存能力：per-CPU freelist 降低锁竞争，COW 引用计数保护共享页，superpage 池支持大页分配。
- 页表能力：`copyin/copyinstr` 可接入 pgtbl 统计路径，支持页表打印和 copyin 计数实验。
- 文件系统能力：支持符号链接、mmap 文件映射、按 `LAB_FS` 限定大文件能力避免跨实验拖慢。
- 并发能力：lock 实验的 `kalloctest/bcachetest` 路径做过收敛，线程实验包含 `uthread/ph/barrier`。
- 构建与测试能力：补齐多个 `grade-lab-*`，按 `conf/lab.mk` 切换实验目标，并修复对象文件/镜像复用导致的假失败。

### 9. 关键调试复盘

#### 问题 A：`xv6top` 一运行就 kerneltrap

现象：

```text
$ xv6top
scause 0x000000000000000f
sepc=0x0000000080007946 stval=0x0000003fffff8000
panic: kerneltrap
```

根因：`struct mon_snapshot` 大约 4240 bytes，旧实现把它放在 `sys_monstat()` 或用户主函数栈上，超过 xv6 4KB 内核栈边界。<br>

解决：<br>
- 内核侧使用 `monitor_copyout_snapshot()` 的静态缓冲。
- 用户侧 `xv6top/xv6mond` 用文件级静态快照。

结果：`xv6top` 可启动并连续刷新，不再触发 kerneltrap。

#### 问题 B：Top syscall 被 monstat 污染

现象：监控器每秒调用 `monstat`，Top syscall 一直显示 `monstat`。<br>
解决：`user/xv6top.c:219` 排序时跳过 `SYS_monstat`。<br>
结果：Top syscall 更真实反映业务行为，如 `read/write/open`。<br>

#### 问题 C：终端被 MON 行刷屏

现象：后台 `xv6mond -i 10 &` 会持续打印 `MON|...`，影响 shell 输入。<br>
解决：`xv6mond` 改用 APC 控制串隐藏协议；host bridge 解析原始串口日志。<br>
结果：同一终端继续执行 xv6 命令，GUI 仍能更新。<br>

#### 问题 D：自动注入命令时序不稳定

现象：早期方案自动向 QEMU 输入 `xv6mond`，命令被启动日志打碎，出现 `exec ... failed`。<br>
解决：QEMU 保持直连交互，不再做脆弱自动注入；进入 shell 后手动执行 `xv6mond -i 10 &`。<br>
结果：交互链路稳定，启动流程可控。<br>

#### 问题 E：total 多实验 page fault 路径互相覆盖

现象：lazy/COW 和 mmap 都需要处理 `scause=13/15`，直接采用单分支逻辑会破坏另一方。<br>
解决：`trap.c` 中先调用 `handle_user_page_fault()`，失败后按 VMA 查找并从文件回填页面。<br>
结果：lazy/COW 与 mmap 可以共存，监控器也能统计 page fault。<br>

#### 问题 F：多实验系统调用号冲突

现象：`trace/sysinfo/sigalarm/symlink/mmap` 分别来自不同实验，默认编号会重叠，导致用户态桩函数和内核分发表错配。

解决：统一编号：`trace=22`、`sysinfo=23`、`sigalarm=24`、`sigreturn=25`、`symlink=26`、`mmap=27`、`munmap=28`、`monstat=29`。

结果：`user/usys.pl`、`user/user.h`、`kernel/syscall.h`、`kernel/syscall.c` 一致，系统调用入口稳定。

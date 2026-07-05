# xv6 系统监控仪表盘学习记录（monitor）

## 监视器架构和宏观运作逻辑

### 1. 总体数据流
- 内核侧在关键路径采集计数：`trap/syscall/virtio_disk/uart/bio/log/fs`。
- 所有计数统一汇聚到 `kernel/monitor.c` 中的全局聚合体。
- 用户态通过单一系统调用 `monstat(struct mon_snapshot*)` 拉取完整快照。
- `xv6top` 采用“前后两次快照差分”计算每秒速率指标（PF/s、Disk KB/s、Top Syscalls/s）。

### 2. 五大模块映射
- 进程：进程状态、read/write 调用次数、mmap 数量、映射页数。
- 内存：`total/used/free` + `page_faults`。
- 设备：virtio 读写请求计数、UART 中断计数。
- 文件：bcache 命中率、log 提交频率、inode 锁持有数、活跃 file 数。
- 接口：全局 syscall 计数 + 热点排序。

### 3. 稳定性原则
- 监控失败不影响业务路径：`monstat` 失败仅返回 `-1`，不 `panic`。
- 计数打点尽量贴近现有逻辑，不改变原控制流。
- 保持单一聚合 syscall，避免多接口状态不一致。

## 关键数据结构

### 1. 快照结构（共享内核/用户态）
文件：`kernel/monitor.h`

```c
#define MON_MAX_PROCS NPROC
#define MON_MAX_SYSCALLS 64

struct mon_proc_entry {
  int pid;
  int state;
  char name[16];
  uint64 pages;
  int mmaps;
  uint64 read_calls;
  uint64 write_calls;
};

struct mon_snapshot {
  uint64 total_ticks, user_ticks, kernel_ticks, idle_ticks;
  uint64 page_faults;
  uint64 mem_total, mem_used, mem_free;
  uint64 disk_read_reqs, disk_write_reqs, uart_intrs;
  uint64 bcache_requests, bcache_hits, bcache_misses;
  uint64 log_commits, inode_locks_held, active_files;
  uint64 syscall_counts[MON_MAX_SYSCALLS];
  int proc_count;
  struct mon_proc_entry procs[MON_MAX_PROCS];
};
```

### 2. 内核聚合体
文件：`kernel/monitor.c`

```c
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
```

### 3. 进程扩展字段
文件：`kernel/proc.h`

```c
uint64 mon_read_calls;
uint64 mon_write_calls;
```

用于在 syscall 分发处按进程粒度计数（非全局计数）。

## 监视器具体实现和关键程序

### M0：基线与分支
- 在 `total` 提交基线：
  - `chore(total): baseline snapshot before monitor dashboard`
- 基线上创建 `monitor` 分支开发。

### M1：统一 syscall 接口
- 新增 syscall 号：`SYS_monstat 29`（`kernel/syscall.h`）。
- 用户态桩函数：`user/usys.pl` 新增 `entry("monstat")`。
- 用户态声明：`user/user.h` 新增 `int monstat(struct mon_snapshot *);`。
- 实现位置：`kernel/sysproc.c::sys_monstat()`，由 `monitor_collect()` 填充后 `copyout`。

关键片段：
```c
uint64 sys_monstat(void)
{
  uint64 useraddr;
  struct mon_snapshot snap;
  if(argaddr(0, &useraddr) < 0)
    return -1;
  monitor_collect(&snap);
  if(copyout(myproc()->pagetable, useraddr, (char *)&snap, sizeof(snap)) < 0)
    return -1;
  return 0;
}
```

### M2：进程与内存
- `trap.c`：page fault 分支中 `monitor_page_fault()`。
- `trap.c`：定时中断分 user/kernel/idle 口径打点。
- `monitor_collect()`：
  - 进程页数统计采用“`[0, p->sz)` + 全部有效 VMA 区间”逐页 walk。
  - 统计 `mmaps/read_calls/write_calls`。

关键片段：
```c
uint64 pages = count_mapped_pages_range(p->pagetable, 0, p->sz);
for(int vi = 0; vi < N_VMA; vi++){
  if(!p->vmas[vi].valid) continue;
  mmaps++;
  pages += count_mapped_pages_range(p->pagetable,
                                    p->vmas[vi].addr,
                                    p->vmas[vi].addr + p->vmas[vi].length);
}
```

### M3：设备
- `virtio_disk.c::virtio_disk_rw()` 增加读写请求计数。
- `uart.c::uartintr()` 增加 UART 中断计数。

### M4：文件与接口
- `bio.c::bget()`：命中/未命中统计。
- `log.c::commit()`：事务提交计数。
- `fs.c::ilock/iunlock`：inode 锁持有计数增减。
- `file.c`：新增 `fileactivecount()` 扫描 `ftable`。
- `syscall.c::syscall()`：统一 syscall 全局计数；`read/write` 同步记录到当前进程。

### M5：xv6top 程序
文件：`user/xv6top.c`
- 1 秒刷新（`sleep(10)`）。
- `\033[2J\033[H` 清屏。
- 展示 CPU/内存/设备/文件/接口 + 进程表。
- Top syscalls 按“相邻两次快照差值”排序，并排除 `monstat` 本身，避免自激增。

### M6：回归
- 编译：`make -j4 kernel/kernel fs.img` 通过。
- 回归：`./grade-lab-thread` 的功能项通过（见下节打印证据）。

## 开发中遇到的困难记录，调试分析及解决途径（需用源码和打印信息记录）

### 问题 1：`make` 默认目标并不会完整构建内核+用户态
#### 现象打印
```text
$ make -j4
make: 'kernel/entry.o' is up to date.
```

#### 分析
`Makefile` 的首个目标不是 `kernel/kernel`，直接 `make` 只会触发默认首目标，导致误判“已构建完成”。

#### 解决途径
改为显式构建目标：
```text
make -j4 kernel/kernel fs.img
```

#### 结果
完整触发内核、用户程序（含 `_xv6top`）和 `fs.img` 生成。

---

### 问题 2：全局/进程 syscall 统计容易互相污染
#### 风险点源码
```c
// kernel/syscall.c
p->trapframe->a0 = syscalls[num]();
monitor_syscall(num);
if(num == SYS_read) monitor_proc_rw(p, 0);
else if(num == SYS_write) monitor_proc_rw(p, 1);
```

#### 分析
如果只做全局计数，进程表中 read/write 列将缺失；如果只做进程计数，Top syscall 无法计算。

#### 解决途径
双轨计数：
- 全局：`monitor_syscall(num)`
- 进程：仅 `read/write` 更新 `p->mon_read_calls/p->mon_write_calls`

#### 结果
仪表盘可同时展示“全局热点”和“进程读写行为”。

---

### 问题 3：Top syscall 会被监控程序自身调用“污染”
#### 现象
`xv6top` 每秒调用 `monstat`，若参与排序，Top 永远被 `monstat` 占据。

#### 修复源码
```c
for(int i = 1; i < MON_MAX_SYSCALLS; i++){
  if(i == SYS_monstat)
    continue;
  uint64 d = cur.syscall_counts[i] - prev.syscall_counts[i];
  ...
}
```

#### 结果
Top syscall 更能反映业务调用（如 `read/write/open`）。

---

### 问题 4：回归测试得分中出现非功能性扣分
#### 现象打印
```text
== Test answers-thread.txt == answers-thread.txt: FAIL
    Cannot read answers-thread.txt
...
Score: 55/60
```

#### 分析
该项为答案文件缺失，不是监控实现引入的功能回归。

#### 解决途径
将其归类为“评测环境缺失项”，不作为监控代码功能故障；功能测试项（`uthread/ph_safe/ph_fast/barrier/time`）均通过。

#### 结论
监控改动未破坏 thread 核心行为。

## 进阶优化补录（资源保护 / 防御性编程 / 低扰动准确性）

### A. 资源保护：高频 `monstat` 节流缓存
#### 背景
`monstat` 每次都要扫描 `NPROC` 与页表，若被高频调用，会放大 CPU 开销。

#### 优化实现
- 在 `kernel/monitor.c` 增加 `mon_cache`：同一 `tick` 内返回缓存快照，避免重复重算。

关键代码：
```c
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
```

#### 效果
即便恶意进程高频请求，重计算频率仍被限制在“每 tick 最多一次”。

---

### B. 防御性编程：异常 VMA 区间与计数器下溢
#### 背景
- VMA 统计若直接 `addr + length`，存在越界或溢出风险。
- inode 锁计数在并发递减时，可能下溢变成超大无符号值。

#### 优化实现
- 增加 `safe_end_addr()` 对 `length<=0`、`MAXVA`、加法溢出进行裁剪。
- `monitor_inode_lock_delta(-1)` 改为 CAS 递减并在 0 处饱和，避免下溢。

关键代码：
```c
if(sub > old)
  sub = old;
if(__sync_bool_compare_and_swap(&mon.inode_locks_held, old, old - sub))
  return;
```

#### 效果
异常映射不再破坏统计范围，锁计数在并发下保持合法区间。

---

### C. 低扰动与准确性：差分保护与大对象栈溢出修复
#### 问题现象（真实崩溃）
```text
$ xv6top
scause 0x000000000000000f
sepc=0x0000000080007946 stval=0x0000003fffff8000
panic: kerneltrap
```

#### 根因分析
- `struct mon_snapshot` 大小约 `4240` bytes。
- 旧实现在 `sys_monstat()` 和 `monitor_collect()` 使用大栈对象，触发 4KB 内核栈溢出。
- 旧 `xv6top` 也在用户栈放置 `prev/cur` 两份快照，进一步增加风险。

#### 解决途径
1. 内核侧去栈化：
- `monitor_collect()` 改为“直接写入调用者缓冲”，不再创建本地大对象。
- 新增 `monitor_copyout_snapshot()`，使用带锁静态缓冲 `mon_userbuf.snap` 做 `copyout`。
2. 用户侧去栈化：
- `xv6top` 将 `prev/cur` 改为文件级静态变量（BSS）。
3. 差分容错：
- 新增 `delta_u64(cur, prev)`，当 `cur < prev` 时返回 0，防止显示负向跳变。

关键代码（用户态）：
```c
static struct mon_snapshot prev_snap;
static struct mon_snapshot cur_snap;

static uint64 delta_u64(uint64 cur, uint64 prev){
  if(cur >= prev) return cur - prev;
  return 0;
}
```

#### 修复后验证打印
```text
$ (printf "xv6top\n"; sleep 2) | timeout 20s make qemu
...
hart 1 starting
hart 2 starting
init: starting sh
$
```
- 修复后未再出现 `kerneltrap` panic。

#### 回归结果
```text
$ ./grade-lab-thread
uthread: OK
ph_safe: OK
ph_fast: OK
barrier: OK
time: OK
Score: 55/60
```
注：`answers-thread.txt` 缺失导致评分扣分，不属于监控功能回归。

## M7（TCP 监视器）实现与调试复盘（最终版）

### 最终目标
- 在不新增 xv6 内核设备驱动的前提下，实现“xv6 终端可交互 + GUI 实时监控 + 异常退出可恢复”。

### 最终架构（当前生效）
1. xv6 侧采样器：`user/xv6mond.c`
- 通过 `monstat` 采样 CPU/内存/磁盘/缓存/进程等指标。
- 输出协议仍为 `MON|k=v|...`，但采用 APC 控制串封装（`ESC _ ... ESC \`），终端不直显。

2. host 侧桥接：`tools/mon_tcp_bridge.py`
- 持续读取 `target/monitor/qemu-console.log`。
- 同时支持两类提取：
  - 普通文本行 `MON|...\n`
  - APC 封装 `ESC _ MON|... ESC \`
- 将监控行广播到 `127.0.0.1:7007`。

3. GUI 展示：`tools/mon_gui.py`
- TCP 订阅监控流并实时更新面板。
- 断线自动重连。

4. 启动编排：`tools/qemu_tcpmon.sh` + `make qemu-tcpmon`
- 终端A直接进入 qemu（与 `make qemu` 一致）。
- 脚本托管 bridge/GUI 生命周期，退出自动清理。

### 关键调试问题与修复

#### 问题 A：客户端收不到数据（早期）
- 现象：bridge 已监听，但 GUI 无数据。
- 根因：旧 qemu 进程占用镜像写锁，新会话未真正启动。
- 修复：启动前清理残留 qemu，后续脚本增加残留进程清理。

#### 问题 B：自动注入命令时序导致串扰
- 现象：`xv6mond` 命令被打碎，出现 `exec ... failed`。
- 根因：系统启动日志和注入输入并发交织。
- 修复：不再依赖脆弱注入流程，改为手工在 shell 稳定后启动。

#### 问题 C：强退后 bridge/GUI 残留
- 现象：重复启动后出现多实例/重复窗口。
- 根因：缺少单实例与 PID 托管。
- 修复：`flock` 运行锁 + pidfile + 启动前 stale 清理 + `trap cleanup`。

#### 问题 D：终端交互被破坏
- 现象：某些中间方案下终端输入异常。
- 根因：`script|pipe` 链路引入复杂 TTY 控制。
- 修复：QEMU 直连当前终端，日志镜像仅用于 bridge，不再劫持交互链路。

#### 问题 E：终端刷 MON 行影响操作
- 现象：`xv6mond -i 10 &` 后持续刷屏。
- 根因：监控协议与交互输出共用 UART 文本可视通道。
- 修复：将 `MON|...` 改为 APC 隐藏控制串承载；bridge 解析隐藏负载，GUI 继续更新。

### 最终使用方式
1. 终端A：`make qemu-tcpmon`
2. 进入 xv6 `$` 后按需执行：`xv6mond -i 10 &`
3. 在同一终端继续执行 xv6 命令；GUI 持续更新且终端不显示 `MON|...`。
4. 退出 qemu（`Ctrl-a x`）后可直接再次启动，无需手工清场。

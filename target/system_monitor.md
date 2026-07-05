xv6 全能系统监控仪表盘：开发指南
选择“系统监控仪表盘”是非常有眼光且极具挑战的项目。这个项目的核心在于：迫使你去揭开 xv6 的“盖子”，把内核里藏着的那些关键数据“拽”到屏幕上来。

打造一个完全覆盖操作系统五大核心功能（进程、内存、设备、文件、接口）的全能观测工具，让你在编写 C 代码的同时，建立起上帝视角的内核大局观。

🛠 核心开发逻辑
xv6 原生并没有提供足够丰富的接口来导出底层状态。你的核心任务是在内核空间采集数据，并通过新增的系统调用（System Calls）将结构化的数据安全地传递到用户空间，最后由用户态程序（如 xv6-top）进行动态渲染。

🚀 五大核心监控模块
本监控器将按操作系统的经典理论框架划分为五个维度：

1. 进程管理（处理器调度与状态）
这是仪表盘的基石，直观展示系统的执行流。

展示内容：

全局 CPU 使用率：User Time（用户态）、Kernel Time（内核态）、Idle Time（空闲时间）。

进程列表：PID、State（UNUSED, SLEEPING, RUNNABLE, RUNNING, ZOMBIE）、Name。

实现路径：

编写 sys_getprocs 系统调用，安全拷贝内核的 ptable。

在 trap.c 的时钟中断逻辑中累加全局 CPU 滴答计数器。

2. 内存管理（物理与虚拟存储）
从宏观分配到微观映射，掌控系统的空间资源。

展示内容：

全局内存：Total RAM（总物理内存）、Used（已分配页数）、Free（剩余页数）。

高阶指标：系统每秒的 Page Faults（缺页中断）次数。

进程级内存：每个进程占用的物理页数（Pages）。

实现路径：

在 kalloc.c 中遍历空闲链表获取全局内存状态。

若系统实现了 Lazy Allocation，可在 trap.c 的缺页处理分支中增加计数器。

3. 设备管理（底层硬件 I/O）—— [进阶新增]
打破纯软件视角的局限，监控操作系统如何与外部硬件打交道。

展示内容：

磁盘 I/O 吞吐：当前磁盘的读写请求频率（如 Reads/s, Writes/s）。

终端交互：UART（串口控制台）中断触发次数。

实现路径：

深入 virtio_disk.c，在磁盘请求队列的压入与完成处增加读写计数。

在 uart.c 的中断处理函数中记录硬件响应事件。

4. 文件管理（持久化与缓存）—— [进阶新增]
揭示文件系统的性能瓶颈与缓存机制。

展示内容：

Buffer Cache 命中率：展示 bcache 的总请求数与命中次数。

文件锁状态：系统中当前活跃的 inode/file 锁数量。

实现路径：

修改 bio.c 中的 bget 函数，统计尝试获取 block 时的 Cache Hit 和 Cache Miss。

监控文件系统日志（Logging）的事务提交频率。

5. 接口管理（系统调用流量监控）
监控系统作为“软硬件接口”的繁忙程度。

展示内容：

统计最活跃的系统调用（例如 read, write, fork 等）。

实现路径：

在 syscall.c 的分发路由（syscall 数组映射处）中插入全局计数器。

🖼 最终成品预览 (UI Mockup)
你的 QEMU 窗口中运行 xv6-top 程序的预期终端布局：

Plaintext
+-----------------------------------------------------------------+
|  XV6 SYSTEM MONITOR (All 5 OS Functions)        [Refresh: 1s]   |
+-----------------------------------------------------------------+
| [Process/CPU] CPU: [==========     ] 60%  (Sys: 40%, User: 20%) |
| [Memory]      RAM: [====    ] 200/128MB   | Page Faults: 15/s   |
| [Device I/O]  Disk: 45 KB/s (R:30 W:15)   | UART Int: 120       |
| [File System] Cache Hit Rate: 85%         | Active Locks: 3     |
+-----------------------------------------------------------------+
| PID   STATE     NAME     PAGES  MMAPS  SYSCALLS (Read/Write)    |
| 1     SLEEPING  init     4      0      10 / 5                   |
| 2     RUNNING   shell    8      1      150 / 80                 |
| 3     RUNNABLE  xv6-top  12     0      5000 / 0                 |
+-----------------------------------------------------------------+
| [Interface] TOP SYSCALLS: read(5200) write(85) fork(12)         |
+-----------------------------------------------------------------+






🗺 实施路线 (Milestones)



M0：基线与分支准备
- 执行内容：在 `total` 提交当前源码/文档基线快照，随后创建 `monitor` 分支。
- 执行命令：
  - `git commit -m "chore(total): baseline snapshot before monitor dashboard"`
  - `git switch -c monitor`
- 验收标准：
  - `git branch --show-current` 输出 `monitor`
  - `git log -1 --oneline` 可见基线提交

M1：监控内核骨架与统一接口
- 执行内容：新增聚合快照结构 `struct mon_snapshot`，新增单一系统调用 `monstat`。
- 关键改动：
  - 新增 `kernel/monitor.h` 与 `kernel/monitor.c`
  - 新增 `SYS_monstat=29`，并打通 `syscall.c/sysproc.c/user.h/usys.pl`
- 验收标准：
  - 内核和用户态成功编译
  - `monstat` 能将快照安全 `copyout`

M2：进程与内存面板
- 执行内容：
  - 进程表导出 `pid/state/name/pages/mmaps/read_calls/write_calls`
  - 全局内存导出 `total/used/free`
  - 缺页计数 `page_faults`（在 page-fault trap 路径累加）
- 关键改动：
  - `trap.c` 增加 page fault 计数
  - `monitor.c` 增加进程页数统计（兼容 lazy/cow/mmap）
  - `proc.h/proc.c` 增加进程级 read/write 计数器
- 验收标准：
  - `xv6top` 进程表正常显示
  - 内存与缺页统计随负载变化

M3：设备面板
- 执行内容：
  - 统计磁盘读写请求次数
  - 统计 UART 中断触发次数
- 关键改动：
  - `virtio_disk.c`：在 `virtio_disk_rw()` 累加读写请求
  - `uart.c`：在 `uartintr()` 累加中断计数
- 验收标准：
  - 执行 `find/stressfs/cat` 后设备计数有明显增量

M4：文件与接口面板
- 执行内容：
  - 文件：bcache 请求/命中/未命中、log 提交频率、inode 锁持有数、活跃 file 数
  - 接口：全局 syscall 计数与热点调用
- 关键改动：
  - `bio.c`：`bget()` 中标记 hit/miss
  - `log.c`：`commit()` 计数
  - `fs.c`：`ilock/iunlock` 维护 inode 锁持有数
  - `file.c`：新增 `fileactivecount()`
  - `syscall.c`：每次系统调用分发统一计数
- 验收标准：
  - Cache Hit Rate、Top Syscalls 面板可随场景变化

M5：`xv6top` 用户态仪表盘
- 执行内容：
  - 新增 `user/xv6top.c`
  - 1 秒刷新、清屏重绘、顶部总览 + 进程表 + Top syscalls
- 关键改动：
  - `Makefile` 增加 `_xv6top` 到 `UPROGS`
- 验收标准：
  - `xv6top` 连续刷新稳定、无输出错乱
  - 窄终端下仍可读（内容不崩坏）

M6：回归与稳定性收敛
- 执行内容：
  - 编译全量目标并运行现有回归测试
  - 清理和约束监控逻辑，避免影响原有功能
- 本轮结果：
  - `make -j4 kernel/kernel fs.img` 通过
  - `./grade-lab-thread` 通过功能项：`uthread/ph_safe/ph_fast/barrier/time`
  - `answers-thread.txt` 缺失导致总分扣分（不属于监控功能回归）
- 验收标准：
  - 不新增 `kerneltrap/panic`
  - 不回退既有系统调用与 mmap/fs 主路径行为

指标口径说明（本项目当前版本）
- CPU：以 1 秒窗口计算 `busy/idle`，并给出 `sys/user` 占比。
- 内存：`mem_total = PHYSTOP - PGROUNDUP(end)`；`mem_used = total - free`。
- 磁盘吞吐：基于请求数估算 `KB/s`（请求数 * `BSIZE`）。
- 文件锁状态：`inode_locks_held + active_files`，分别代表当前 inode 睡眠锁持有数与 ftable 活跃项。

🧠 进阶优化

1. 资源保护（Resource Protection）
- 快照缓存节流：`monstat` 在同一 `tick` 内复用缓存快照，避免高频重复遍历进程页表。
- 边界保护：对 VMA 统计使用安全区间计算（检测 `addr + length` 溢出与 `MAXVA` 越界）。
- 计数保护：`inode_locks_held` 采用原子 CAS 递减，避免并发下下溢为超大无符号数。

2. 极端/恶意场景与防御性编程
- 场景 A：用户进程恶意高频调用 `monstat` 造成观测开销放大。  
  防御：同一 `tick` 复用快照，不重复扫描 `NPROC` 和页表。
- 场景 B：非法或异常内存映射边界（例如长度异常、地址靠近 `MAXVA`）。  
  防御：VMA 统计前做 `length<=0`、`start>=MAXVA`、`overflow`、`end>MAXVA` 截断。
- 场景 C：计数器在并发更新时出现反向波动导致用户态误判。  
  防御：`xv6top` 所有速率采用 `delta_u64(cur, prev)`（若 `cur<prev` 则按 0 处理）。

3. 低扰动与监测准确性平衡
- 低扰动：打点仅加在已有关键路径末端，不改变业务路径控制流；监控失败返回 `-1`，不触发 `panic`。
- 准确性：
  - CPU：按 `user/kernel/idle` tick 口径统计。
  - 内存页：进程页数由页表 walk + VMA 区间合并统计，兼容 lazy/cow/mmap。
  - 接口：全局 syscall 与进程读写双轨计数，并在 Top 中剔除 `monstat` 自激干扰。

M7：并行运行能力（方案2：独立通道）可行性评估与最小落地

当前 `total` 架构客观结论
- 当前平台是 `qemu -machine virt`，xv6 仅接入 1 个主控制台 UART（`UART0=0x10000000`），中断只处理 `UART0_IRQ` 与 `VIRTIO0_IRQ`。
- `Makefile` 当前 `LAB=thread`，网络栈（`e1000/net/sysnet`）与用户态 `nettests` 不参与构建。
- 因此“直接再开一个终端 `make qemu` 共用同一个 `fs.img`”不可行（QEMU 对 `fs.img` 加写锁）。

方案2可行性判定
- 结论：可行，但“纯内核小改”无法一步到位；必须新增/复用一个独立输出通道。
- 按当前代码基线，复杂度从低到高可分三档：

2.A 最小可行（推荐先做）
- 思路：不改 xv6 设备驱动，先在 QEMU 侧把同一串口输出镜像到独立文件/Socket；主机 GUI 只消费 `MON|...` 结构化行。
- 实现要点：
  - `xv6mond` 后台模式输出机器可解析摘要（不清屏）。
  - `Makefile` 提供 `qemu-monitor` 启动项：保留交互 shell，同时将串口流复制到 `monitor.sock` 或 `monitor.log`。
  - 主机侧 Python GUI/脚本从 `monitor.sock` 读流绘图。
- 优点：开发成本最低，不改中断/驱动，能尽快实现“监视器窗口独立显示 + shell 可继续做任务”。
- 缺点：监控数据仍来自同一 UART 数据流（逻辑独立，物理通道未完全隔离）。

2.B 中期增强（真正独立 I/O 通道）
- 思路：引入新前端设备（如 virtio-serial port）承载监控数据，console 保持给 shell。
- 实现要点：
  - QEMU 新增 `virtio-serial` / `virtserialport`。
  - xv6 增加最小发送驱动（仅 tx）与 monitor 输出 API。
- 优点：监控与交互完全分离，观测不污染 shell。
- 缺点：需要新增设备驱动，复杂度显著上升。

2.C 高成本方案（网络通道）
- 思路：复用 `LAB_NET` 的 e1000/udp 能力发送指标到 host GUI。
- 优点：通道隔离好，扩展到远程可视化自然。
- 缺点：当前 `LAB=thread` 基线下需引入 net 子系统，变更范围大，不适合“先简单”。

M7 分阶段实施路线（先简单）
- Step 1（v1）：先做 2.A
  - 新增 `xv6mond`（后台摘要输出）与固定协议 `MON|ts=...|cpu=...|...`。
  - 新增 `qemu-monitor` 启动命令，输出镜像到 host 文件/Socket。
  - 新增 host 侧最小 GUI（折线图 + 关键数值卡片）。
- Step 2（v2）：评估并升级到 2.B
  - 若 v1 仍出现 shell 输出干扰，则进入 virtio-serial 独立通道实现。
- Step 3（v3，可选）：再考虑 2.C 网络化扩展。

M7 验收标准
- 在同一个 xv6 实例中：
  - shell 可持续执行实验命令（如 `find/stressfs/usertests`）。
  - 监控窗口持续刷新指标，无需抢占当前终端输入。
- 压测下不引入新增 `kerneltrap/panic`，且监控开销可控。

M7.1：Socket 与日志文件方案对比（当前基线）

为什么你会倾向 socket（这是对的）
- Socket 本身是 OS 里非常核心的 IPC/通信抽象，具备“实时流式、可被多个消费者订阅、易于后续扩展到远端”的工程优势。
- 相比单纯写日志文件，socket 更适合“监视器常驻 + 图形窗口实时刷新”的目标。

在当前 `monitor` 基线下（QEMU 5.1.0 + `LAB=thread`）的客观可行性
- 可行：采用“host 侧 socket 分发”实现，xv6 侧仍走当前 UART 输出。
- 原因：当前架构无现成第二串口驱动/virtio-serial 驱动；直接在 xv6 内核里做独立设备通道成本过高。
- 风险可控：不改内核中断拓扑，不引入 net/e1000 子系统，先保证主线实验稳定。

建议采用的最小 Socket 路径（v1）
1. xv6 侧：新增 `xv6mond` 后台程序，固定输出协议行（如 `MON|tick=...|cpu=...`）。
2. host 侧：启动 `bridge` 进程读取 QEMU 控制台流，过滤 `MON|` 行并转发到本地 socket。
3. GUI 侧：独立图形工具连接该 socket 实时绘图，终端继续用于 xv6 任务。

日志文件 vs Socket 的优缺点（v1 阶段）
- 日志文件：
  - 优点：实现最简单、可回放。
  - 缺点：实时性与并发订阅能力弱，GUI 读取体验差。
- Socket：
  - 优点：低延迟流式、天然适合实时 GUI、后续可扩展多客户端。
  - 缺点：需要一个 host 侧 bridge 进程（但改动可控）。

M7.2 决策（已对齐）
- 采用：`xv6mond + host socket bridge + 独立 GUI`。
- 原则：先简单可用，不先引入 xv6 侧新设备驱动；后续再评估升级到真正物理独立通道（virtio-serial）。

M7.3：TCP 方案落地（已实现，v1）
- xv6 侧：新增 `xv6mond`（后台采样器）
  - 输出协议：`MON|k=v|k=v...`（通过隐藏控制串承载，终端不直显）
  - 常用用法：`xv6mond -i 10`（每秒）或 `xv6mond -n 30`（采样 30 次）
  - 为保证终端可交互，`qemu-tcpmon` 默认不自动拉起（避免持续刷屏）。
- host 侧：新增 TCP 桥与 GUI
  - `tools/mon_tcp_bridge.py`：从 QEMU 控制台日志提取 `MON|` 行，转发到 `127.0.0.1:7007`
  - bridge 同时支持普通文本 `MON|...` 与 APC 封装 `ESC _ MON|... ESC \\` 两种输入。
  - `tools/mon_gui.py`：连接 TCP 实时显示关键指标
- 启动编排：新增 `make qemu-tcpmon`
  - 在当前终端直接进入 QEMU（与 `make qemu` 交互方式一致）
  - 由 `tools/qemu_tcpmon.sh` 托管 bridge/GUI/QEMU 生命周期

M7.4：TCP v1 使用方式
1. 终端 A：启动 xv6 + TCP 桥 + GUI（自动）
- `make qemu-tcpmon`
2. 终端A直接进入 xv6（与 `make qemu` 一致）。
3. 需要监控数据时手工运行：`xv6mond -i 10 &`。
4. 如需无 GUI 模式：`make qemu-tcpmon-nogui`。

M7.5：当前限制与后续升级
- v1 仍复用单 UART 输出（逻辑分流到 TCP），在极端刷屏场景下可能与 shell 文本交织。
- 若后续需要“物理通道完全独立”，升级路线是 M7 v2：引入 `virtio-serial` 专用通道。

M7.6：交互体验改进（已实现）
- GUI 自动化：
  - `qemu-tcpmon` 默认自动拉起 GUI（无需额外终端）。
  - 退出 qemu 时，脚本自动清理 bridge 与 GUI 进程（生命周期托管）。
  - 若主机缺失 `tkinter`，会打印提示并跳过自动 GUI，不中断 xv6 运行。
- 终端A无刷屏：
  - `xv6mond` 的监控数据通过隐藏控制串传输给 bridge，终端不显示 `MON|...`。
- 资源与单实例保护：
  - `qemu-tcpmon` 增加运行锁（`flock`）防止并发重复启动。
  - 启动时会清理历史残留 `bridge/gui` 进程和 pid 文件，避免强退后重复开窗。

M7.7：更新后的推荐启动方式
1. 终端A：`make qemu-tcpmon`
2. 终端A进入 xv6 shell，可直接执行 xv6 命令。
3. 只有在需要 GUI 监控时，再手工执行 `xv6mond -i 10 &`。
4. 退出 qemu（`Ctrl-a x` 或异常退出）后，再次 `make qemu-tcpmon` 不会累积旧 GUI/bridge。

M7.8：当前生效架构摘要（Final）
1. `make qemu-tcpmon`：终端A直连 qemu，脚本托管 bridge/GUI 生命周期。
2. `xv6mond`：按需启动，监控数据走 APC 隐藏承载，不污染交互终端。
3. `mon_tcp_bridge.py`：从 `target/monitor/qemu-console.log` 提取监控协议并广播 TCP。
4. `mon_gui.py`：订阅 TCP 实时显示，断连自动重连。

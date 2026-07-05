// Saved registers for kernel context switches.
struct context {
  uint64 ra;
  uint64 sp;

  // callee-saved
  uint64 s0;
  uint64 s1;
  uint64 s2;
  uint64 s3;
  uint64 s4;
  uint64 s5;
  uint64 s6;
  uint64 s7;
  uint64 s8;
  uint64 s9;
  uint64 s10;
  uint64 s11;
};

// Per-CPU state.
struct cpu {
  struct proc *proc;          // The process running on this cpu, or null.
  struct context context;     // swtch() here to enter scheduler().
  int noff;                   // Depth of push_off() nesting.
  int intena;                 // Were interrupts enabled before push_off()?
};

extern struct cpu cpus[NCPU];

// per-process data for the trap handling code in trampoline.S.
// sits in a page by itself just under the trampoline page in the
// user page table. not specially mapped in the kernel page table.
// the sscratch register points here.
// uservec in trampoline.S saves user registers in the trapframe,
// then initializes registers from the trapframe's
// kernel_sp, kernel_hartid, kernel_satp, and jumps to kernel_trap.
// usertrapret() and userret in trampoline.S set up
// the trapframe's kernel_*, restore user registers from the
// trapframe, switch to the user page table, and enter user space.
// the trapframe includes callee-saved user registers like s0-s11 because the
// return-to-user path via usertrapret() doesn't return through
// the entire kernel call stack.
struct trapframe {
  /*   0 */ uint64 kernel_satp;   // kernel page table
  /*   8 */ uint64 kernel_sp;     // top of process's kernel stack
  /*  16 */ uint64 kernel_trap;   // usertrap()
  /*  24 */ uint64 epc;           // saved user program counter
  /*  32 */ uint64 kernel_hartid; // saved kernel tp
  /*  40 */ uint64 ra;
  /*  48 */ uint64 sp;
  /*  56 */ uint64 gp;
  /*  64 */ uint64 tp;
  /*  72 */ uint64 t0;
  /*  80 */ uint64 t1;
  /*  88 */ uint64 t2;
  /*  96 */ uint64 s0;
  /* 104 */ uint64 s1;
  /* 112 */ uint64 a0;            //store exec parameters   and  receive return( if failed, return negative number  )
  /* 120 */ uint64 a1;            //store exec parameters
  /* 128 */ uint64 a2;
  /* 136 */ uint64 a3;
  /* 144 */ uint64 a4;
  /* 152 */ uint64 a5;
  /* 160 */ uint64 a6;
  /* 168 */ uint64 a7;            //syscall number; so first time this register stores sys_exec
  /* 176 */ uint64 s2;
  /* 184 */ uint64 s3;
  /* 192 */ uint64 s4;
  /* 200 */ uint64 s5;
  /* 208 */ uint64 s6;
  /* 216 */ uint64 s7;
  /* 224 */ uint64 s8;
  /* 232 */ uint64 s9;
  /* 240 */ uint64 s10;
  /* 248 */ uint64 s11;
  /* 256 */ uint64 t3;
  /* 264 */ uint64 t4;
  /* 272 */ uint64 t5;
  /* 280 */ uint64 t6;
};

// VMA数组长度
#define N_VMA 16

// vma结构体定义
struct vma {
  int valid;          // 标记 该VMA槽位是否被使用
  uint64 addr;        // 映射的起始va
  int length;         // 映射的长度 (Byte)
  int prot;           // 权限 (PROT_READ / PROT_WRITE)
  int flags;          // 共享/私有  ： MAP_SHARED的修改对所有进程有效，需要写回disk；  MAP_PRIVATE 的修改只对当前进程有效，可以丢弃
  struct file *f;     // 指向被映射的文件的指针
  int offset;         // 文件偏移量 ( Lab10 允许假定为 0)
};



enum procstate { UNUSED, SLEEPING, RUNNABLE, RUNNING, ZOMBIE };

// Per-process state：进程指针
struct proc {
  struct spinlock lock;

  // p->lock must be held when using these:
  enum procstate state;        // Process state
  struct proc *parent;         // Parent process
  void *chan;                  // If non-zero, sleeping on chan
  int killed;                  // If non-zero, have been killed
  int xstate;                  // Exit status to be returned to parent's wait
  int pid;                     // Process ID

  // these are private to the process, so p->lock need not be held.
  uint64 kstack;               // Virtual address of kernel stack：进程对应的内核栈（内核代码在进程的内核堆栈上执行）
  uint64 sz;                   // Size of process memory (bytes)
  pagetable_t pagetable;       // User page table

  /* change： process kernel_pagetable */
  pagetable_t k_pagetable;    // User kernel pagetable  

  struct trapframe *trapframe; // data page for trampoline.S
  struct context context;      // swtch() here to run process
  struct file *ofile[NOFILE];  // Open files
  struct inode *cwd;           // Current directory
  char name[16];               // Process name (debugging)

  //增加trace的标志位
  int tracemask;
  //新增：alarm
  bool alarming;          // 是否处理完当前的sigalarm 的 返回函数
  int tick_count;              // 记录tick次数
  int target_interval;         // 目标指定的中断间隔
  uint64 outtime_handler;      // 报警处理函数的虚拟地址 (不要用 void*)
  struct trapframe *alarmtrapframe;   //保存time imterupt 之前的trapframe
  uint64 mon_read_calls;       // monitor: read syscall count for this proc
  uint64 mon_write_calls;      // monitor: write syscall count for this proc
  // 进程的vma数组
  struct vma vmas[N_VMA];
};

extern struct proc proc[NPROC];

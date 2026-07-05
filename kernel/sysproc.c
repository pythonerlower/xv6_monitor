#include "types.h"
#include "riscv.h"
#include "defs.h"
#include "date.h"
#include "param.h"
#include "memlayout.h"
#include "spinlock.h"
#include "proc.h"
//补充的头文件定义
#include "sysinfo.h"
#include "monitor.h"


uint64
sys_exit(void)
{
  int n;
  if(argint(0, &n) < 0)
    return -1;
  exit(n);
  return 0;  // not reached
}

uint64
sys_getpid(void)
{
  return myproc()->pid;
}

uint64
sys_fork(void)
{
  return fork();
}

uint64
sys_wait(void)
{
  uint64 p;
  if(argaddr(0, &p) < 0)
    return -1;
  return wait(p);
}

//保存 内存调整前的内存边界
uint64
sys_sbrk(void)
{
  int addr;
  int n;

  if(argint(0, &n) < 0)
    return -1;
  addr = myproc()->sz;
  if(growproc(n) < 0)
    return -1;
  return addr;
}

uint64
sys_sleep(void)
{
  int n;
  uint ticks0;

  if(argint(0, &n) < 0)
    return -1;
  acquire(&tickslock);
  ticks0 = ticks;
#ifdef LAB_TRAPS
  int printed_bt = 0;
#endif
  while(ticks - ticks0 < n){
    if(myproc()->killed){
      release(&tickslock);
      return -1;
    }
#ifdef LAB_TRAPS
    if(!printed_bt){
      backtrace();
      printed_bt = 1;
    }
#endif
    sleep(&ticks, &tickslock);
  }
  release(&tickslock);
  return 0;
}

uint64
sys_kill(void)
{
  int pid;

  if(argint(0, &pid) < 0)
    return -1;
  return kill(pid);
}

// return how many clock tick interrupts have occurred
// since start.
uint64
sys_uptime(void)
{
  uint xticks;

  acquire(&tickslock);
  xticks = ticks;
  release(&tickslock);
  return xticks;
}

uint64
sys_trace(void)
{
  int mask;
  if(argint(0, &mask) < 0){
    return -1;
  }
  myproc()->tracemask = mask;
  return 0;
}

uint64
sys_sysinfo(void)
{
  struct sysinfo kernel_info;
  uint64 useraddr = 0;
  if(argaddr(0, &useraddr) < 0){
    return -1;
  }
  kernel_info.freemem = getfreemem();
  kernel_info.nproc = getpnum();
  if(copyout(myproc()->pagetable, useraddr, (char *)&kernel_info, sizeof(kernel_info)) < 0)
    return -1;

  return 0;
}

uint64
sys_sigalarm(void)
{
  int n;
  uint64 fn;
  struct proc *p = myproc();
  if(!p->alarming){
    if(argint(0, &n) < 0 || argaddr(1, &fn) < 0)
      panic("sigalarm参数接收失败");

    p->alarming = false;
    p->target_interval = n;
    p->outtime_handler = fn;
    p->tick_count = 0;
  }
  return 1;
}

uint64
sys_sigreturn(void)
{
  struct proc *p = myproc();
  if(!p->alarming || !p->alarmtrapframe){
    printf("非法调用sigreturn，请检查是否开启sigalarm\n"); 
    return 0;
  }
  memmove(p->trapframe, p->alarmtrapframe, sizeof(struct trapframe));
  p->alarming = false;

  return p->trapframe->a0;
}

uint64
sys_monstat(void)
{
  uint64 useraddr;

  if(argaddr(0, &useraddr) < 0)
    return -1;

  if(monitor_copyout_snapshot(myproc()->pagetable, useraddr) < 0)
    return -1;
  return 0;
}

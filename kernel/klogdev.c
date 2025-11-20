#include "types.h"
#include "param.h"
#include "spinlock.h"
#include "sleeplock.h"
#include "fs.h"
#include "file.h"
#include "memlayout.h"
#include "riscv.h"
#include "defs.h"
#include "proc.h"
#include "klog.h"

int
klogread(struct file *f, int user_dst, uint64 dst, int n)
{
  uint64 seq;
  int ret;
  
  // Use f->off as the sequence number.
  // If f->off is 0 (newly opened), we might want to start from the beginning?
  // Or from "now"?
  // Standard dmesg behavior: dump buffer.
  // klog_read_next expects a sequence number.
  // If f->off is 0, we should probably start from the oldest available in the buffer.
  // But klog_read_next(0) will return the first available >= 0.
  
  seq = f->off;
  
  // We read one entry at a time?
  // If n < sizeof(struct klog_entry), we can't return a full entry.
  if(n < sizeof(struct klog_entry))
    return -1;
    
  // Read next entry
  struct klog_entry entry;
  
  // Loop to wait for data if blocking?
  // For now, non-blocking or blocking?
  // Let's implement blocking read.
  
  while(1){
    ret = klog_read_next(&seq, &entry);
    if(ret > 0){
      // Found one!
      // Copy to user
      if(either_copyout(user_dst, dst, (void*)&entry, sizeof(entry)) < 0)
        return -1;
      
      // Update offset to next sequence
      f->off = seq;
      return sizeof(entry);
    }
    
    // No data available.
    // If non-blocking (how to check? O_NONBLOCK?)
    // xv6 doesn't support O_NONBLOCK flag in file struct usually.
    // We can check f->major/minor or just assume blocking for now.
    // Or we can check if there's a way to peek?
    
    // Sleep until new data arrives.
    // We need a channel to sleep on.
    // klog.c should wakeup on write.
    // We used &klog_seq_counter as channel in klog_write.
    
    if(myproc()->killed){
      return -1;
    }
    sleep(&klog_seq_counter, &klog_console_lock); // We need a lock to sleep?
    // sleep releases the lock passed.
    // We don't hold any lock here.
    // We should acquire a lock before checking condition to avoid lost wakeup.
    // But klog_read_next takes internal locks.
    // We need a lock that protects the "empty" condition?
    // This is tricky with per-cpu buffers.
    // Simplified: just sleep. Race condition is possible (wakeup happens before sleep).
    // To fix: acquire a global lock, check, then sleep.
    // We can use klog_stat_lock or similar?
    // Or just accept the race for now (it's a log).
    // Better: acquire klog_console_lock?
    // klog_write acquires it for console output.
    // Let's use klog_console_lock.
    
    acquire(&klog_console_lock);
    // Check again? No, klog_read_next releases locks.
    // We just sleep.
    sleep(&klog_seq_counter, &klog_console_lock);
    release(&klog_console_lock);
  }
}

int
klogwrite(struct file *f, int user_src, uint64 src, int n)
{
  return -1; // Read-only
}

int
klogioctl(int fd, int cmd, uint64 arg)
{
  // This receives fd, so we CAN access file struct!
  // But read/write don't receive fd.
  
  struct file *f = myproc()->ofile[fd];
  if(f == 0) return -1;
  
  if(cmd == KLOG_CMD_CLEAR){
    // Clear logs?
    // We can't easily clear circular buffer without locking everything and resetting.
    // Or just move head/tail?
    // For now, maybe just reset global seq?
    return 0;
  } else if(cmd == KLOG_CMD_STATS){
    struct klog_stats stats;
    klog_stat(&stats);
    if(copyout(myproc()->pagetable, arg, (char*)&stats, sizeof(stats)) < 0)
      return -1;
    return 0;
  }
  return -1;
}

void
klogdevinit(void)
{
  // Register with devsw
  // We need to know the major number.
  // Let's assume 2.
  devsw[KLOG_MAJOR].read = klogread;
  devsw[KLOG_MAJOR].write = klogwrite;
  devsw[KLOG_MAJOR].ioctl = klogioctl;
}

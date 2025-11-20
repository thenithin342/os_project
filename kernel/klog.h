#ifndef XV6_KLOG_H
#define XV6_KLOG_H

#include "types.h"
#include "param.h"
#include "spinlock.h"

// Configuration
#define KLOG_MSG_SIZE   128
#define KLOG_BUF_ENTRIES 128 // Entries per CPU

// Log entry structure
struct klog_entry {
  uint64 timestamp; // Nanoseconds since boot
  uint64 seq;       // Global sequence number
  int    cpu;       // CPU ID
  char   msg[KLOG_MSG_SIZE];
};

// Statistics
struct klog_stats {
  uint64 dropped;
  uint64 total_writes;
};

// Public API
void klog_init(void);
void klog_write(const char *fmt, ...);
void klog_vprintf(const char *fmt, va_list ap);
int  klog_read(int cpu, uint64 dst, int n);
int  klog_read_next(uint64 *last_seq, uint64 dst);
void klog_stat(struct klog_stats *stats);

extern struct spinlock klog_console_lock;
extern uint64 klog_seq_counter;

#endif

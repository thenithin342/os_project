#include "types.h"
#include "param.h"
#include "memlayout.h"
#include "riscv.h"
#include "spinlock.h"
#include "defs.h"
#include "klog.h"
#include <stdarg.h>

struct klog_buffer {
  struct spinlock lock;
  struct klog_entry entries[KLOG_BUF_ENTRIES];
  uint64 head; // Write index (monotonic)
  uint64 tail; // Read index (monotonic)
};

struct klog_buffer klog_buffers[NCPU];
struct klog_stats klog_stats;
struct spinlock klog_stat_lock;

// Global sequence number
uint64 klog_seq_counter = 0;

static char digits[] = "0123456789abcdef";
struct spinlock klog_console_lock;
extern volatile int panicking; // defined in printf.c

void
klog_init(void)
{
  initlock(&klog_stat_lock, "klog_stat");
  initlock(&klog_console_lock, "klog_cons");
  for(int i = 0; i < NCPU; i++){
    initlock(&klog_buffers[i].lock, "klog_buf");
    klog_buffers[i].head = 0;
    klog_buffers[i].tail = 0;
  }
}

uint64
klog_get_time(void)
{
  return r_cycle(); // Placeholder for ns timestamp
}

// Helper to append char to buffer
static void
klog_putc(char *buf, int *idx, int max, char c)
{
  if(*idx < max - 1){
    buf[(*idx)++] = c;
  }
}

static void
klog_printint(char *buf, int *idx, int max, long long xx, int base, int sign)
{
  char tmp[20];
  int i;
  unsigned long long x;

  if(sign && (sign = (xx < 0)))
    x = -xx;
  else
    x = xx;

  i = 0;
  do {
    tmp[i++] = digits[x % base];
  } while((x /= base) != 0);

  if(sign)
    tmp[i++] = '-';

  while(--i >= 0)
    klog_putc(buf, idx, max, tmp[i]);
}

static void
klog_printptr(char *buf, int *idx, int max, uint64 x)
{
  int i;
  klog_putc(buf, idx, max, '0');
  klog_putc(buf, idx, max, 'x');
  for (i = 0; i < (sizeof(uint64) * 2); i++, x <<= 4)
    klog_putc(buf, idx, max, digits[x >> (sizeof(uint64) * 8 - 4)]);
}

// Formats string into buf, returns length
static int
klog_vsnprintf(char *buf, int max, const char *fmt, va_list ap)
{
  int i, cx, c0, c1, c2;
  char *s;
  int idx = 0;

  for(i = 0; (cx = fmt[i] & 0xff) != 0; i++){
    if(cx != '%'){
      klog_putc(buf, &idx, max, cx);
      continue;
    }
    i++;
    c0 = fmt[i+0] & 0xff;
    c1 = c2 = 0;
    if(c0) c1 = fmt[i+1] & 0xff;
    if(c1) c2 = fmt[i+2] & 0xff;
    
    if(c0 == 'd'){
      klog_printint(buf, &idx, max, va_arg(ap, int), 10, 1);
    } else if(c0 == 'l' && c1 == 'd'){
      klog_printint(buf, &idx, max, va_arg(ap, uint64), 10, 1);
      i += 1;
    } else if(c0 == 'l' && c1 == 'l' && c2 == 'd'){
      klog_printint(buf, &idx, max, va_arg(ap, uint64), 10, 1);
      i += 2;
    } else if(c0 == 'u'){
      klog_printint(buf, &idx, max, va_arg(ap, uint32), 10, 0);
    } else if(c0 == 'l' && c1 == 'u'){
      klog_printint(buf, &idx, max, va_arg(ap, uint64), 10, 0);
      i += 1;
    } else if(c0 == 'l' && c1 == 'l' && c2 == 'u'){
      klog_printint(buf, &idx, max, va_arg(ap, uint64), 10, 0);
      i += 2;
    } else if(c0 == 'x'){
      klog_printint(buf, &idx, max, va_arg(ap, uint32), 16, 0);
    } else if(c0 == 'l' && c1 == 'x'){
      klog_printint(buf, &idx, max, va_arg(ap, uint64), 16, 0);
      i += 1;
    } else if(c0 == 'l' && c1 == 'l' && c2 == 'x'){
      klog_printint(buf, &idx, max, va_arg(ap, uint64), 16, 0);
      i += 2;
    } else if(c0 == 'p'){
      klog_printptr(buf, &idx, max, va_arg(ap, uint64));
    } else if(c0 == 'c'){
      klog_putc(buf, &idx, max, va_arg(ap, uint));
    } else if(c0 == 's'){
      if((s = va_arg(ap, char*)) == 0)
        s = "(null)";
      for(; *s; s++)
        klog_putc(buf, &idx, max, *s);
    } else if(c0 == '%'){
      klog_putc(buf, &idx, max, '%');
    } else if(c0 == 0){
      break;
    } else {
      klog_putc(buf, &idx, max, '%');
      klog_putc(buf, &idx, max, c0);
    }
  }
  buf[idx] = 0;
  return idx;
}

void
klog_vprintf(const char *fmt, va_list ap)
{
  struct klog_buffer *buf;
  struct klog_entry *entry;
  uint64 seq, ts;
  int cpu;

  push_off(); // Disable interrupts
  cpu = cpuid();
  buf = &klog_buffers[cpu];
  
  acquire(&buf->lock);
  
  uint64 idx = buf->head % KLOG_BUF_ENTRIES;
  entry = &buf->entries[idx];
  
  seq = __sync_fetch_and_add(&klog_seq_counter, 1);
  ts = klog_get_time();
  
  entry->seq = seq;
  entry->timestamp = ts;
  entry->cpu = cpu;
  
  klog_vsnprintf(entry->msg, KLOG_MSG_SIZE, fmt, ap);
  
  buf->head++;
  
  release(&buf->lock);

  // Console output
  if(!panicking)
    acquire(&klog_console_lock);
  
  for(char *p = entry->msg; *p; p++)
    consputc(*p);
  
  if(!panicking)
    release(&klog_console_lock);

  wakeup(&klog_seq_counter);

  pop_off();
}

void
klog_write(const char *fmt, ...)
{
  va_list ap;
  va_start(ap, fmt);
  klog_vprintf(fmt, ap);
  va_end(ap);
}

int
klog_read(int cpu, uint64 dst, int n)
{
  struct klog_buffer *buf;
  int count = 0;
  
  if(cpu < 0 || cpu >= NCPU) return -1;
  
  buf = &klog_buffers[cpu];
  
  acquire(&buf->lock);
  
  uint64 head = buf->head;
  uint64 tail = head > KLOG_BUF_ENTRIES ? head - KLOG_BUF_ENTRIES : 0;
  
  uint64 count_avail = head - tail;
  if(count_avail > n) count_avail = n;
  
  for(uint64 i = 0; i < count_avail; i++){
    struct klog_entry *e = &buf->entries[(tail + i) % KLOG_BUF_ENTRIES];
    if(either_copyout(1, dst + i * sizeof(struct klog_entry), (void*)e, sizeof(struct klog_entry)) < 0){
      release(&buf->lock);
      return -1;
    }
  }
  
  release(&buf->lock);
  return count_avail;
}

// Find the next entry with seq >= *last_seq across all CPUs
// Returns 1 if found (and copies to dst), 0 if not.
// Updates *last_seq to entry->seq + 1.
int
klog_read_next(uint64 *last_seq, struct klog_entry *dst)
{
  struct klog_entry *best = 0;
  uint64 min_seq = -1; // Max uint64
  int best_cpu = -1;

  // This is a bit inefficient (locks all CPUs), but simple.
  // To avoid holding all locks, we can scan one by one and remember the best candidate?
  // But the buffer might change.
  // For now, let's just iterate and lock one by one, finding the best candidate.
  // There's a race if we release lock, but for logging it's acceptable.
  
  for(int i = 0; i < NCPU; i++){
    struct klog_buffer *buf = &klog_buffers[i];
    acquire(&buf->lock);
    
    uint64 head = buf->head;
    uint64 tail = head > KLOG_BUF_ENTRIES ? head - KLOG_BUF_ENTRIES : 0;
    
    // Search this buffer for the first entry >= *last_seq
    for(uint64 j = tail; j < head; j++){
      struct klog_entry *e = &buf->entries[j % KLOG_BUF_ENTRIES];
      if(e->seq >= *last_seq){
        if(e->seq < min_seq){
          min_seq = e->seq;
          best = e; // Warning: pointing to volatile buffer without lock?
          // We need to copy it NOW or hold lock.
          // We can't hold 8 locks easily.
          // Let's copy the candidate to a temp stack var?
          // But we need to find the GLOBAL minimum.
        }
        break; // Found the oldest in this buffer that satisfies condition
      }
    }
    release(&buf->lock);
  }
  
  // Re-acquire lock for the best CPU to verify and copy?
  // Or just copy during the scan?
  // If we copy during scan, we might overwrite a "better" one found later.
  // Correct approach:
  // 1. Snapshot the heads/tails of all buffers? No.
  // 2. We need to find the globally smallest seq >= *last_seq.
  //    Since buffers are sorted by seq, we just look at the "current" candidate in each buffer.
  //    But we don't know where "current" is for each buffer relative to *last_seq without searching.
  
  // Optimized approach:
  // We can't easily do this without locking.
  // Let's just do a best effort:
  // Loop CPUs, find the smallest seq >= *last_seq.
  // Copy it.
  
  struct klog_entry temp;
  int found = 0;
  
  for(int i = 0; i < NCPU; i++){
    struct klog_buffer *buf = &klog_buffers[i];
    acquire(&buf->lock);
    uint64 head = buf->head;
    uint64 tail = head > KLOG_BUF_ENTRIES ? head - KLOG_BUF_ENTRIES : 0;
    
    for(uint64 j = tail; j < head; j++){
      struct klog_entry *e = &buf->entries[j % KLOG_BUF_ENTRIES];
      if(e->seq >= *last_seq){
        if(e->seq < min_seq){
          min_seq = e->seq;
          temp = *e;
          found = 1;
        }
        break; // Done with this CPU
      }
    }
    release(&buf->lock);
  }
  
  if(found){
    if(either_copyout(1, (uint64)dst, (void*)&temp, sizeof(temp)) < 0)
      return -1;
    *last_seq = temp.seq + 1;
    return 1;
  }
  
  return 0;
}

void
klog_stat(struct klog_stats *stats)
{
  acquire(&klog_stat_lock);
  *stats = klog_stats;
  release(&klog_stat_lock);
}

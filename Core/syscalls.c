/* Minimal newlib glue: heap for malloc() (used once by the Helix decoder) and stubs. */
#include <sys/stat.h>
#include <errno.h>
#include <stdint.h>

extern uint8_t _end, _heap_limit;
static uint8_t *brk_ptr = &_end;

void *_sbrk(int incr)
{
    uint8_t *prev = brk_ptr;
    if (brk_ptr + incr > &_heap_limit) { errno = ENOMEM; return (void *)-1; }
    brk_ptr += incr;
    return prev;
}
int _write(int fd, const char *p, int n) { (void)fd; (void)p; return n; }
int _read(int fd, char *p, int n) { (void)fd; (void)p; (void)n; return 0; }
int _close(int fd) { (void)fd; return -1; }
int _fstat(int fd, struct stat *st) { (void)fd; st->st_mode = S_IFCHR; return 0; }
int _isatty(int fd) { (void)fd; return 1; }
int _lseek(int fd, int o, int w) { (void)fd; (void)o; (void)w; return 0; }
int _getpid(void) { return 1; }
int _kill(int pid, int sig) { (void)pid; (void)sig; errno = EINVAL; return -1; }
void _exit(int c) { (void)c; for (;;) { } }

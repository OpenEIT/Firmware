/*
 * Minimal newlib stubs for a bare-metal ADuCM350 build.
 *
 * The SEGGER project linked newlib with SEMIHOSTING, so every printf()
 * (test_Fail/test_Pass/test_Perf in test_common.c) executes BKPT 0xAB.
 * With no debugger attached that is a HardFault, so the board hangs as soon
 * as anything prints. Here printf output is simply discarded; the real data
 * path goes through test_print() -> adi_UART_BufTx(), which is unaffected.
 */
#include <sys/stat.h>
#include <errno.h>
#include <stdint.h>

extern char end;            /* from ADuCM350.ld: start of heap */
extern char __heap_end__;   /* from ADuCM350.ld: end of heap   */

void *_sbrk(int incr)
{
    static char *brk = &end;
    char *prev = brk;
    if (brk + incr > &__heap_end__) { errno = ENOMEM; return (void *)-1; }
    brk += incr;
    return prev;
}

int  _write(int fd, const char *buf, int len) { (void)fd; (void)buf; return len; }
int  _read (int fd, char *buf, int len)       { (void)fd; (void)buf; (void)len; return 0; }
int  _close(int fd)                           { (void)fd; return -1; }
int  _lseek(int fd, int off, int whence)      { (void)fd; (void)off; (void)whence; return 0; }
int  _fstat(int fd, struct stat *st)          { (void)fd; st->st_mode = S_IFCHR; return 0; }
int  _isatty(int fd)                          { (void)fd; return 1; }
int  _getpid(void)                            { return 1; }
int  _kill(int pid, int sig)                  { (void)pid; (void)sig; errno = EINVAL; return -1; }
void _exit(int status)                        { (void)status; for (;;) { } }

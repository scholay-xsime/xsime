// Preloaded by a test into one program: moves its steady clock forward by the
// milliseconds in a shared file, so that a 60 second limit needs no 60 seconds.
// With XSIME_CLOCK_WALL its other clocks go along, as when the computer sleeps.
#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

static const volatile long long *g_shift;
static int g_wall;

__attribute__((constructor)) static void Open(void) {
    const char *program = getenv("XSIME_CLOCK_PROGRAM");
    const char *path = getenv("XSIME_CLOCK_SHIFT");
    if (!program || !path || strcmp(program, program_invocation_short_name) != 0) return;
    const int file = open(path, O_RDONLY | O_CLOEXEC);
    if (file < 0) return;
    void *map = mmap(NULL, sizeof(long long), PROT_READ, MAP_SHARED, file, 0);
    close(file);
    if (map != MAP_FAILED) g_shift = map;
    g_wall = getenv("XSIME_CLOCK_WALL") != NULL;
}

static void Move(struct timespec *time, long long milliseconds) {
    time->tv_sec += milliseconds / 1000;
    time->tv_nsec += milliseconds % 1000 * 1000000;
    if (time->tv_nsec >= 1000000000) { ++time->tv_sec; time->tv_nsec -= 1000000000; }
    if (time->tv_nsec < 0) { --time->tv_sec; time->tv_nsec += 1000000000; }
}

int clock_gettime(clockid_t clock, struct timespec *time) {
    static int (*real)(clockid_t, struct timespec *);
    if (!real) real = dlsym(RTLD_NEXT, "clock_gettime");
    const int result = real(clock, time);
    if (!result && g_shift && (clock == CLOCK_MONOTONIC || (g_wall && (clock == CLOCK_REALTIME || clock == CLOCK_BOOTTIME)))) Move(time, *g_shift);
    return result;
}

// The kernel waits on the true clock: give it the true deadline.
int pthread_cond_clockwait(pthread_cond_t *condition, pthread_mutex_t *mutex, clockid_t clock,
                           const struct timespec *deadline) {
    static int (*real)(pthread_cond_t *, pthread_mutex_t *, clockid_t, const struct timespec *);
    if (!real) real = dlsym(RTLD_NEXT, "pthread_cond_clockwait");
    struct timespec until = *deadline;
    if (clock == CLOCK_MONOTONIC && g_shift) Move(&until, -*g_shift);
    return real(condition, mutex, clock, &until);
}

/* bsd_kern.c - the kernel services under the imported code: memory, time,
 * callouts, task queues, random numbers, and the small rest. No threads:
 * a queued task runs when bsd_run_pending() is called, a callout when
 * bsd_tick() reaches its time. */
#include "bsd_compat.h"
#include "port.h"

void *bsd_os;
struct thread bsd_thread0;
struct mtx Giant;
MALLOC_DEFINE(M_DEVBUF, "devbuf", "device driver memory");
MALLOC_DEFINE(M_TEMP, "temp", "misc temporary data buffers");
MALLOC_DEFINE(M_IFADDR, "ifaddr", "interface address");
MALLOC_DEFINE(M_IFMADDR, "ether_multi", "link-level multicast address");

/* ------------------------------------------------------------------ memory */
/* in front of every piece: its size, for realloc() */
struct mhdr {
    size_t size;
    size_t magic;
};
#define MHDR_MAGIC ((size_t)0x6d616c6cUL)

void *bsd_malloc(size_t size, struct malloc_type *type, int flags)
{
    struct mhdr *h = port_alloc(sizeof(*h) + size);

    if (h == NULL) {
        /* FreeBSD's M_WAITOK waits for memory and never fails, and its
         * callers do not look. Nothing can wait here: stop, instead of
         * going on into a NULL pointer */
        if (flags & M_WAITOK)
            port_panic("malloc(M_WAITOK): out of memory");
        return NULL;
    }
    h->size = size;
    h->magic = MHDR_MAGIC;
    if (flags & M_ZERO)
        memset(h + 1, 0, size);
    return h + 1;
}

void bsd_free(void *p, struct malloc_type *type)
{
    struct mhdr *h;

    if (p == NULL)
        return;
    h = (struct mhdr *)p - 1;
    if (h->magic != MHDR_MAGIC)
        port_panic("free: not from malloc, or freed twice");
    h->magic = 0;
    port_free(h);
}

void *bsd_realloc(void *p, size_t size, struct malloc_type *type, int flags)
{
    struct mhdr *h;
    void *n;

    if (p == NULL)
        return bsd_malloc(size, type, flags);
    h = (struct mhdr *)p - 1;
    if (h->magic != MHDR_MAGIC)
        port_panic("realloc: not from malloc");
    if (size <= h->size)
        return p;
    n = bsd_malloc(size, type, flags & ~M_ZERO);
    if (n == NULL)
        return NULL;
    memcpy(n, p, h->size);
    if (flags & M_ZERO)
        memset((char *)n + h->size, 0, size - h->size);
    bsd_free(p, type);
    return n;
}

counter_u64_t counter_u64_alloc(int flags)
{
    return bsd_malloc(sizeof(uint64_t), M_DEVBUF, flags | M_ZERO);
}

void counter_u64_free(counter_u64_t c)
{
    bsd_free(c, M_DEVBUF);
}

/* memory the card can reach */
struct dma_region {
    struct dma_region *next;
    char *va;
    uint32_t phys;
    size_t size;
    int used;
};
static struct dma_region *dma_regions;

void *bsd_dma_alloc(size_t size, uint32_t *phys)
{
    struct dma_region *r;

    for (r = dma_regions; r != NULL; r = r->next)
        if (!r->used && r->size == size)
            break;
    if (r == NULL) {
        r = port_alloc(sizeof(*r));
        if (r == NULL)
            return NULL;
        r->va = port_dma_alloc(bsd_os, (unsigned)size, &r->phys);
        if (r->va == NULL) {
            port_free(r);
            return NULL;
        }
        r->size = size;
        r->next = dma_regions;
        dma_regions = r;
    }
    r->used = 1;
    if (phys)
        *phys = r->phys;
    return r->va;
}

void bsd_dma_free(void *p)
{
    struct dma_region *r;

    for (r = dma_regions; r != NULL; r = r->next)
        if (r->va == (char *)p) {
            r->used = 0;
            return;
        }
}

#ifdef BSD_MEM_RELEASE
/* bsd_mem_release()'s half for the pieces here: they are forgotten, used or not */
void bsd_dma_forget(void)
{
    struct dma_region *r;

    while ((r = dma_regions) != NULL) {
        dma_regions = r->next;
        port_free(r);
    }
}
#endif

vm_paddr_t bsd_vtophys(const void *p)
{
    struct dma_region *r;

    for (r = dma_regions; r != NULL; r = r->next)
        if ((const char *)p >= r->va && (const char *)p < r->va + r->size)
            return r->phys + (uint32_t)((const char *)p - r->va);
    return 0;
}

void *contigmalloc(unsigned long size, struct malloc_type *type, int flags,
    vm_paddr_t low, vm_paddr_t high, unsigned long alignment, vm_paddr_t boundary)
{
    void *p = bsd_dma_alloc(size, NULL);

    if (p != NULL && (flags & M_ZERO))
        memset(p, 0, size);
    return p;
}

/* ------------------------------------------------------------------ time */
const int hz = 100;
/* as FreeBSD's kern_clock.c: the counter starts ten minutes before it wraps
 * around, so that code which cannot take the wrap shows it soon; and "now"
 * is far from 0, which net80211 uses for "never" (ic_lastscan) */
volatile int ticks = INT_MAX - 100 * 10 * 60;
uint64_t bsd_uptime_ms;

void getmicrouptime(struct timeval *tv)
{
    tv->tv_sec = (time_t)(bsd_uptime_ms / 1000);
    tv->tv_usec = (suseconds_t)(bsd_uptime_ms % 1000) * 1000;
}

void getnanouptime(struct timespec *ts)
{
    ts->tv_sec = (time_t)(bsd_uptime_ms / 1000);
    ts->tv_nsec = (long)(bsd_uptime_ms % 1000) * 1000000;
}

sbintime_t getsbinuptime(void)
{
    return (sbintime_t)(bsd_uptime_ms / 1000) * SBT_1S + (sbintime_t)(bsd_uptime_ms % 1000) * SBT_1MS;
}

int tvtohz(struct timeval *tv)
{
    int64_t t = (int64_t)tv->tv_sec * hz + (tv->tv_usec + (1000000 / hz - 1)) / (1000000 / hz) + 1;

    return t > INT_MAX ? INT_MAX : t < 1 ? 1 : (int)t;
}

/* FreeBSD's kern_time.c */
int ratecheck(struct timeval *lasttime, const struct timeval *mininterval)
{
    struct timeval tv, delta;

    getmicrouptime(&tv);
    delta = tv;
    timevalsub(&delta, lasttime);
    if (timevalcmp(&delta, mininterval, >=) || (lasttime->tv_sec == 0 && lasttime->tv_usec == 0)) {
        *lasttime = tv;
        return 1;
    }
    return 0;
}

int ppsratecheck(struct timeval *lasttime, int *curpps, int maxpps)
{
    int now = ticks;

    if (lasttime->tv_sec == 0 || (u_int)(now - (int)lasttime->tv_sec) >= (u_int)hz) {
        lasttime->tv_sec = now;
        *curpps = 1;
        return maxpps != 0;
    }
    (*curpps)++;
    return maxpps < 0 || *curpps <= maxpps;
}

void (*bsd_sleep_poll)(void);
static const void *woken;       /* what the last wakeup() was for */

void bsd_wakeup(const void *chan)
{
    woken = chan;
}

int bsd_sleep(const void *chan, struct mtx *mtx, int timo_ticks)
{
    unsigned us = timo_ticks <= 0 || timo_ticks > BSD_SLEEP_MAX_US / (1000000 / hz) ?
        BSD_SLEEP_MAX_US : (unsigned)timo_ticks * (1000000 / hz);
    unsigned waited;
    int depth = 0, result = EWOULDBLOCK;

    if (mtx != NULL) {              /* FreeBSD gives the mutex up while it sleeps */
        depth = mtx->mtx_depth;
        mtx->mtx_depth = 0;
    }
    woken = NULL;
    for (waited = 0; waited < us; waited += 250) {
        if (bsd_sleep_poll != NULL)
            bsd_sleep_poll();
        if (chan != NULL && woken == chan) {
            result = 0;
            break;
        }
        port_delay(250);
    }
    if (mtx != NULL)
        mtx->mtx_depth = depth;
    return result;
}

/* ------------------------------------------------------------------ callouts */
static TAILQ_HEAD(, callout) callouts = TAILQ_HEAD_INITIALIZER(callouts);

void callout_init(struct callout *c, int mpsafe)
{
    memset(c, 0, sizeof(*c));
}

void callout_init_mtx(struct callout *c, struct mtx *mtx, int flags)
{
    memset(c, 0, sizeof(*c));
    c->c_lock = mtx;
    c->c_flags = flags & CALLOUT_RETURNUNLOCKED;
}

/* 1 if it was pending (and so was cancelled), -1 if it was not */
int callout_stop(struct callout *c)
{
    int was = (c->c_iflags & CALLOUT_PENDING) != 0;

    if (was)
        TAILQ_REMOVE(&callouts, c, c_link);
    c->c_iflags &= ~CALLOUT_PENDING;
    c->c_flags &= ~CALLOUT_ACTIVE;
    return was ? 1 : -1;
}

/* 1 if it was pending (and so was moved) */
int callout_reset(struct callout *c, int to_ticks, void (*func)(void *), void *arg)
{
    int was = (c->c_iflags & CALLOUT_PENDING) != 0;

    if (was)
        TAILQ_REMOVE(&callouts, c, c_link);
    if (to_ticks <= 0)
        to_ticks = 1;
    c->c_time = (int)((unsigned)ticks + (unsigned)to_ticks);
    c->c_func = func;
    c->c_arg = arg;
    c->c_iflags |= CALLOUT_PENDING;
    c->c_flags |= CALLOUT_ACTIVE;
    TAILQ_INSERT_TAIL(&callouts, c, c_link);
    return was;
}

int callout_schedule(struct callout *c, int to_ticks)
{
    return callout_reset(c, to_ticks, c->c_func, c->c_arg);
}

/* runs what is due now, the earliest first */
static void callouts_run(void)
{
    for (;;) {
        struct callout *c, *due = NULL;
        struct mtx *lock;
        void (*func)(void *);
        void *arg;
        int unlocked;

        TAILQ_FOREACH(c, &callouts, c_link)
            if ((int)((unsigned)c->c_time - (unsigned)ticks) <= 0 &&
                (due == NULL || (int)((unsigned)c->c_time - (unsigned)due->c_time) < 0))
                due = c;
        if (due == NULL)
            return;
        TAILQ_REMOVE(&callouts, due, c_link);
        due->c_iflags &= ~CALLOUT_PENDING;      /* it stays "active", as in FreeBSD */
        lock = due->c_lock;
        func = due->c_func;
        arg = due->c_arg;
        unlocked = due->c_flags & CALLOUT_RETURNUNLOCKED;
        /* the function may free the callout: it is not touched after this */
        if (lock != NULL)
            mtx_lock(lock);
        func(arg);
        if (lock != NULL && !unlocked)
            mtx_unlock(lock);
    }
}

void bsd_tick(unsigned ms)
{
    static unsigned rest;

    bsd_uptime_ms += ms;
    rest += ms;
    while (rest >= (unsigned)(1000 / hz)) {
        rest -= (unsigned)(1000 / hz);
        ticks = (int)((unsigned)ticks + 1);     /* wraps around */
        callouts_run();
    }
}

/* ------------------------------------------------------------------ task queues */
struct taskqueue {
    TAILQ_ENTRY(taskqueue) tq_link;
    STAILQ_HEAD(, task) tq_queue;
    const char *tq_name;
    struct task *tq_running;
    int tq_blocked;
    int tq_listed;
    int tq_static;
};
static TAILQ_HEAD(, taskqueue) taskqueues = TAILQ_HEAD_INITIALIZER(taskqueues);
static struct taskqueue tq_thread = { .tq_name = "thread", .tq_static = 1 };
static struct taskqueue tq_swi = { .tq_name = "swi", .tq_static = 1 };
static struct taskqueue tq_fast = { .tq_name = "fast", .tq_static = 1 };
struct taskqueue *taskqueue_thread = &tq_thread;
struct taskqueue *taskqueue_swi = &tq_swi;
struct taskqueue *taskqueue_fast = &tq_fast;
#define DT_CALLOUT_ARMED        1
#define DT_DRAIN_IN_PROGRESS    2

static void tq_list(struct taskqueue *q)
{
    if (!q->tq_listed) {
        STAILQ_INIT(&q->tq_queue);
        TAILQ_INSERT_TAIL(&taskqueues, q, tq_link);
        q->tq_listed = 1;
    }
}

struct taskqueue *taskqueue_create(const char *name, int mflags, taskqueue_enqueue_fn enqueue, void *context)
{
    struct taskqueue *q = bsd_malloc(sizeof(*q), M_DEVBUF, M_ZERO);

    if (q == NULL)
        return NULL;
    q->tq_name = name;
    tq_list(q);
    return q;
}

int taskqueue_start_threads(struct taskqueue **tqp, int count, int pri, const char *name, ...)
{
    return 0;                       /* the "thread" is bsd_run_pending() */
}

void taskqueue_thread_enqueue(void *context)
{
}

/* tasks still queued are dropped, as in FreeBSD */
void taskqueue_free(struct taskqueue *q)
{
    struct task *t;

    if (q == NULL || q->tq_static)
        return;
    while ((t = STAILQ_FIRST(&q->tq_queue)) != NULL) {
        STAILQ_REMOVE_HEAD(&q->tq_queue, ta_link);
        t->ta_pending = 0;
    }
    TAILQ_REMOVE(&taskqueues, q, tq_link);
    bsd_free(q, M_DEVBUF);
}

int taskqueue_enqueue(struct taskqueue *q, struct task *task)
{
    struct task *ins, *prev = NULL;

    tq_list(q);
    if (task->ta_pending) {         /* queued already: counted */
        if (task->ta_pending < 0xffff)
            task->ta_pending++;
        return 0;
    }
    /* after the last one of its priority or a higher one */
    STAILQ_FOREACH(ins, &q->tq_queue, ta_link) {
        if (ins->ta_priority < task->ta_priority)
            break;
        prev = ins;
    }
    if (prev != NULL)
        STAILQ_INSERT_AFTER(&q->tq_queue, prev, task, ta_link);
    else
        STAILQ_INSERT_HEAD(&q->tq_queue, task, ta_link);
    task->ta_pending = 1;
    return 0;
}

static void tq_run_first(struct taskqueue *q)
{
    struct task *t = STAILQ_FIRST(&q->tq_queue), *before = q->tq_running;
    int pending = t->ta_pending;

    STAILQ_REMOVE_HEAD(&q->tq_queue, ta_link);
    t->ta_pending = 0;
    q->tq_running = t;
    t->ta_func(t->ta_context, pending);     /* may free the task */
    q->tq_running = before;
}

void bsd_run_pending(void)
{
    struct taskqueue *q;

again:
    TAILQ_FOREACH(q, &taskqueues, tq_link)
        if (!q->tq_blocked && !STAILQ_EMPTY(&q->tq_queue)) {
            tq_run_first(q);
            goto again;             /* the task may have changed any queue */
        }
}

/* FreeBSD waits for the task to have run. Here: it is run now */
void taskqueue_drain(struct taskqueue *q, struct task *task)
{
    tq_list(q);
    if (task->ta_pending) {
        int pending = task->ta_pending;
        struct task *before = q->tq_running;

        STAILQ_REMOVE(&q->tq_queue, task, task, ta_link);
        task->ta_pending = 0;
        q->tq_running = task;
        task->ta_func(task->ta_context, pending);
        q->tq_running = before;
    }
}

void taskqueue_drain_all(struct taskqueue *q)
{
    tq_list(q);
    while (!STAILQ_EMPTY(&q->tq_queue))
        tq_run_first(q);
}

void taskqueue_quiesce(struct taskqueue *q)
{
    taskqueue_drain_all(q);
}

void taskqueue_block(struct taskqueue *q)
{
    tq_list(q);
    q->tq_blocked = 1;
}

/* what was queued meanwhile runs at the next bsd_run_pending() */
void taskqueue_unblock(struct taskqueue *q)
{
    tq_list(q);
    q->tq_blocked = 0;
}

int taskqueue_cancel(struct taskqueue *q, struct task *task, u_int *pendp)
{
    tq_list(q);
    if (task->ta_pending)
        STAILQ_REMOVE(&q->tq_queue, task, task, ta_link);
    if (pendp)
        *pendp = task->ta_pending;
    task->ta_pending = 0;
    return q->tq_running == task ? EBUSY : 0;
}

/* a task after a time: a callout that queues it */
static void timeout_task_fire(void *arg)
{
    struct timeout_task *tt = arg;

    tt->f &= ~DT_CALLOUT_ARMED;
    taskqueue_enqueue(tt->q, &tt->t);
}

void bsd_timeout_task_init(struct taskqueue *q, struct timeout_task *tt, int pri, task_fn_t *func, void *context)
{
    TASK_INIT(&tt->t, pri, func, context);
    callout_init(&tt->c, 1);
    tt->q = q;
    tt->f = 0;
}

int taskqueue_enqueue_timeout(struct taskqueue *q, struct timeout_task *tt, int to_ticks)
{
    int res = tt->t.ta_pending;

    tt->q = q;
    if (tt->f & DT_DRAIN_IN_PROGRESS)
        return res;
    if (to_ticks == 0) {
        taskqueue_enqueue(q, &tt->t);
        return res;
    }
    if (tt->f & DT_CALLOUT_ARMED)
        res++;
    else
        tt->f |= DT_CALLOUT_ARMED;
    if (to_ticks < 0)
        to_ticks = -to_ticks;
    callout_reset(&tt->c, to_ticks, timeout_task_fire, tt);
    return res;
}

int taskqueue_cancel_timeout(struct taskqueue *q, struct timeout_task *tt, u_int *pendp)
{
    u_int pending = callout_stop(&tt->c) > 0, pending1 = 0;
    int error = taskqueue_cancel(q, &tt->t, &pending1);

    tt->f &= ~DT_CALLOUT_ARMED;
    if (pendp)
        *pendp = pending + pending1;
    return error;
}

/* as FreeBSD: the timer is stopped (the task does not run for it); a task
 * that is queued already runs */
void taskqueue_drain_timeout(struct taskqueue *q, struct timeout_task *tt)
{
    tt->f |= DT_DRAIN_IN_PROGRESS;
    callout_stop(&tt->c);
    tt->f &= ~DT_CALLOUT_ARMED;
    taskqueue_drain(q, &tt->t);
    tt->f &= ~DT_DRAIN_IN_PROGRESS;
}

/* ------------------------------------------------------------------ random numbers
 * RC4's key stream, as the BSDs' arc4random() was for a long time. What
 * bsd_random_seed() is given decides how hard the numbers are to guess:
 * without it they are the same after every start. */
static struct {
    uint8_t i, j, s[256];
    int ready;
} rs;

static void rs_init(void)
{
    int n;

    for (n = 0; n < 256; n++)
        rs.s[n] = (uint8_t)n;
    rs.i = rs.j = 0;
    rs.ready = 1;
}

static uint8_t rs_byte(void)
{
    uint8_t si, sj;

    rs.i++;
    si = rs.s[rs.i];
    rs.j = (uint8_t)(rs.j + si);
    sj = rs.s[rs.j];
    rs.s[rs.i] = sj;
    rs.s[rs.j] = si;
    return rs.s[(uint8_t)(si + sj)];
}

void bsd_random_seed(const void *bytes, size_t len)
{
    const uint8_t *dat = bytes;
    int n;

    if (!rs.ready)
        rs_init();
    if (len == 0)
        return;
    rs.i--;
    for (n = 0; n < 256; n++) {
        uint8_t si;

        rs.i++;
        si = rs.s[rs.i];
        rs.j = (uint8_t)(rs.j + si + dat[(size_t)n % len]);
        rs.s[rs.i] = rs.s[rs.j];
        rs.s[rs.j] = si;
    }
    rs.j = rs.i;
    for (n = 0; n < 1024; n++)      /* the first bytes of RC4 show the key */
        rs_byte();
}

void bsd_arc4random_buf(void *p, size_t n)
{
    uint8_t *b = p;

    if (!rs.ready) {
        static const char none[] = "vaio98 wifi-open: bsd_random_seed() was not called";
        bsd_random_seed(none, sizeof(none));
    }
    while (n--)
        *b++ = rs_byte();
}

uint32_t bsd_arc4random(void)
{
    uint32_t v;

    bsd_arc4random_buf(&v, sizeof(v));
    return v;
}

long bsd_random(void)
{
    return (long)(bsd_arc4random() & 0x7fffffff);
}

/* ------------------------------------------------------------------ the rest */
int device_printf(device_t dev, const char *fmt, ...)
{
    static char line[384];
    va_list ap;
    int n;

    va_start(ap, fmt);
    n = bsd_vsnprintf(line, sizeof(line), fmt, ap);
    va_end(ap);
    bsd_printf("%s: %s", dev ? device_get_nameunit(dev) : "?", line);
    return n;
}

int bsd_sysctl_out(struct sysctl_req *req, const void *p, size_t len)
{
    if (req->oldptr != NULL) {
        if (req->oldlen - req->oldidx < len)
            return ENOMEM;
        memcpy((char *)req->oldptr + req->oldidx, p, len);
    }
    req->oldidx += len;
    return 0;
}

int sysctl_handle_int(SYSCTL_HANDLER_ARGS)
{
    int v = arg1 != NULL ? *(int *)arg1 : (int)arg2;
    int error = bsd_sysctl_out(req, &v, sizeof(v));

    if (error || req->newptr == NULL)
        return error;
    if (arg1 == NULL)
        return EPERM;
    if (req->newlen != sizeof(int))
        return EINVAL;
    memcpy(arg1, req->newptr, sizeof(int));
    return 0;
}

int sysctl_handle_opaque(SYSCTL_HANDLER_ARGS)
{
    int error = bsd_sysctl_out(req, arg1, (size_t)arg2);

    if (error || req->newptr == NULL)
        return error;
    if (req->newlen != (size_t)arg2)
        return EINVAL;
    memcpy(arg1, req->newptr, (size_t)arg2);
    return 0;
}

int sysctl_handle_string(SYSCTL_HANDLER_ARGS)
{
    int error = bsd_sysctl_out(req, arg1, strlen(arg1) + 1);

    if (error || req->newptr == NULL)
        return error;
    if (arg2 <= 0 || req->newlen >= (size_t)arg2)
        return EINVAL;
    memcpy(arg1, req->newptr, req->newlen);
    ((char *)arg1)[req->newlen] = 0;
    return 0;
}

/* device hints */
#define BSD_NHINTS 8
static struct {
    const char *name, *value;
} hints[BSD_NHINTS];

void bsd_hint_set(const char *name, const char *value)
{
    int i;

    for (i = 0; i < BSD_NHINTS; i++)
        if (hints[i].name == NULL || strcmp(hints[i].name, name) == 0) {
            hints[i].name = name;
            hints[i].value = value;
            return;
        }
}

int resource_string_value(const char *name, int unit, const char *res, const char **valp)
{
    int i;

    for (i = 0; i < BSD_NHINTS && hints[i].name != NULL; i++)
        if (strcmp(hints[i].name, res) == 0) {
            *valp = hints[i].value;
            return 0;
        }
    return ENOENT;
}

/* a number: decimal, or hexadecimal after "0x" */
int resource_int_value(const char *name, int unit, const char *res, int *valp)
{
    const char *s;
    unsigned v = 0, base = 10;

    if (resource_string_value(name, unit, res, &s) != 0)
        return ENOENT;
    if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) {
        base = 16;
        s += 2;
    }
    for (; *s; s++) {
        unsigned d = *s >= '0' && *s <= '9' ? (unsigned)(*s - '0') :
            (*s | 0x20) >= 'a' && (*s | 0x20) <= 'f' ? (unsigned)((*s | 0x20) - 'a') + 10 : 99;

        if (d >= base)
            return EFTYPE;
        v = v * base + d;
    }
    *valp = (int)v;
    return 0;
}

int priv_check(struct thread *td, int priv)
{
    return 0;                       /* every request comes from the driver itself */
}

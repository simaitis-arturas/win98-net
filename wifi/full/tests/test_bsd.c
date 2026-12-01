/* test_bsd.c - the layer of ../bsd from the inside: the part of the host
 * test that sees FreeBSD's side (mbufs, callouts, task queues, the kernel's
 * printf, a request to net80211). test_link.c, which is an ordinary C
 * program, calls it. */
#include "opt_wlan.h"
#include <sys/param.h>
#include <sys/systm.h>
#include <sys/kernel.h>
#include <sys/malloc.h>
#include <sys/mbuf.h>
#include <sys/callout.h>
#include <sys/taskqueue.h>
#include <sys/socket.h>
#include <sys/sockio.h>
#include <net/if.h>
#include <net/if_var.h>
#include <net/if_media.h>
#include <net/ethernet.h>
#include <net80211/ieee80211_var.h>
#include <net80211/ieee80211_ioctl.h>
#include "wlan.h"

int bsd_selftest(void);
int bsd_selftest_scan(struct ieee80211vap *vap, const char *ssid);

static int failures;
#define CHECK(x) do { if (!(x)) { printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #x); failures++; } } while (0)

static char order[32];
static int norder;
static struct taskqueue *tq;
static struct task t1, t2;

static void note(char c)
{
    if (norder < (int)sizeof(order) - 1)
        order[norder++] = c;
    order[norder] = 0;
}

static void task1(void *arg, int pending)
{
    note((char)('0' + pending));
    if (arg != NULL)
        taskqueue_enqueue(tq, &t2);     /* a task queues another */
}

static void task2(void *arg, int pending)
{
    note('b');
}

static void timer(void *arg)
{
    note(*(const char *)arg);
}

static int fmt_is(const char *want, const char *fmt, ...)
{
    static char buf[128];
    va_list ap;

    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    if (strcmp(buf, want) != 0) {
        printf("format: got \"%s\", wanted \"%s\"\n", buf, want);
        return 0;
    }
    return 1;
}

int bsd_selftest(void)
{
    static uint8_t bytes[5000], back[5000];
    static const uint8_t mac[6] = { 0x00, 0x24, 0x2b, 0x12, 0x34, 0x56 };
    struct mbuf *m, *n;
    struct callout c1, c2;
    struct mtx lock;
    unsigned total, total0, nfree0, nfree;
    unsigned i;
    char *p;

    failures = 0;

    /* the kernel's printf */
    CHECK(fmt_is("a -5 005 0x1f 1F 17 |  x|x  |", "a %d %03d %#x %X %o |%3s|%-3s|", -5, 5, 0x1f, 0x1f, 15, "x", "x"));
    CHECK(fmt_is("123456789012 ffffffffffffffff 7", "%jd %llx %zu", (intmax_t)123456789012LL, ~0ULL, (size_t)7));
    CHECK(fmt_is("00:24:2b:12:34:56", "%6D", mac, ":"));
    CHECK(fmt_is("0x5<UP,RUNNING>", "%b", 5, "\20\1UP\2BROADCAST\3RUNNING"));
    CHECK(fmt_is("ab", "%.2s", "abcdef") && fmt_is("  +7", "%+4d", 7) && fmt_is("c%", "%c%%", 'c'));
    CHECK(snprintf(NULL, 0, "%s", "12345") == 5);

    /* device hints */
    {
        const char *str = NULL;
        int v = 0;

        bsd_hint_set("test_number", "0x1f");
        CHECK(resource_int_value("ath", 0, "test_number", &v) == 0 && v == 31);
        CHECK(resource_string_value("ath", 0, "test_number", &str) == 0 && strcmp(str, "0x1f") == 0);
        CHECK(resource_int_value("ath", 0, "rx_chainmask", &v) == ENOENT);
    }

    /* malloc, realloc */
    p = malloc(10, M_TEMP, M_NOWAIT | M_ZERO);
    CHECK(p != NULL && p[0] == 0 && p[9] == 0);
    memset(p, 0x55, 10);
    p = realloc(p, 1000, M_TEMP, M_NOWAIT | M_ZERO);
    CHECK(p != NULL && p[9] == 0x55 && p[10] == 0 && p[999] == 0);
    free(p, M_TEMP);

    /* mbufs: a packet longer than one buffer, cut, copied, joined, trimmed */
    for (i = 0; i < sizeof(bytes); i++)
        bytes[i] = (uint8_t)(i * 7 + (i >> 8));
    bsd_mbuf_stats(&total0, &nfree0);
    m = m_gethdr(M_NOWAIT, MT_DATA);
    CHECK(m != NULL && M_LEADINGSPACE(m) == BSD_MHEAD && M_TRAILINGSPACE(m) == MCLBYTES);
    CHECK(bsd_vtophys(m->m_data) == bsd_mbuf_phys(m, m->m_data) && bsd_vtophys(m->m_data) != 0);
    CHECK(m_append(m, sizeof(bytes), (c_caddr_t)bytes));
    CHECK(m->m_pkthdr.len == (int)sizeof(bytes) && m_length(m, NULL) == sizeof(bytes) && m->m_next != NULL);
    m_copydata(m, 0, sizeof(bytes), (caddr_t)back);
    CHECK(memcmp(bytes, back, sizeof(bytes)) == 0);
    m_copydata(m, 3000, 100, (caddr_t)back);
    CHECK(memcmp(bytes + 3000, back, 100) == 0);
    M_PREPEND(m, 30, M_NOWAIT);                 /* into the leading space */
    CHECK(m != NULL && m->m_pkthdr.len == 5030 && M_LEADINGSPACE(m) == BSD_MHEAD - 30);
    M_PREPEND(m, 200, M_NOWAIT);                /* more than there is: a new mbuf in front */
    CHECK(m != NULL && m->m_pkthdr.len == 5230 && m->m_len == 200 && (m->m_flags & M_PKTHDR));
    m_adj(m, 230);
    CHECK(m->m_pkthdr.len == 5000);
    m = m_pullup(m, 64);                        /* the first mbuf is empty now */
    CHECK(m != NULL && m->m_len >= 64 && memcmp(m->m_data, bytes, 64) == 0);
    n = m_split(m, 1500, M_NOWAIT);
    CHECK(n != NULL && m->m_pkthdr.len == 1500 && n->m_pkthdr.len == 3500);
    m_copydata(n, 0, 3500, (caddr_t)back);
    CHECK(memcmp(bytes + 1500, back, 3500) == 0);
    m_catpkt(m, n);
    CHECK(m->m_pkthdr.len == 5000 && m_length(m, NULL) == 5000);
    n = m_dup(m, M_NOWAIT);
    CHECK(n != NULL && n->m_pkthdr.len == 5000);
    m_copydata(n, 0, 5000, (caddr_t)back);
    CHECK(memcmp(bytes, back, 5000) == 0);
    m_freem(n);
    n = m_copym(m, 100, 50, M_NOWAIT);
    CHECK(n != NULL && n->m_len == 50 && memcmp(n->m_data, bytes + 100, 50) == 0);
    m_freem(n);
    m_adj(m, -4000);
    CHECK(m->m_pkthdr.len == 1000 && m_length(m, NULL) == 1000);
    m_copyback(m, 990, 20, (c_caddr_t)bytes);   /* over the end: it grows */
    CHECK(m->m_pkthdr.len == 1010);
    m_copydata(m, 990, 20, (caddr_t)back);
    CHECK(memcmp(bytes, back, 20) == 0);
    m = m_defrag(m, M_NOWAIT);
    CHECK(m != NULL && m->m_next == NULL && m->m_len == 1010 && m->m_pkthdr.len == 1010);
    {
        struct m_tag *t = m_tag_alloc(1234, 5, 8, M_NOWAIT);
        CHECK(t != NULL);
        m_tag_prepend(m, t);
        CHECK(m_tag_locate(m, 1234, 5, NULL) == t && m_tag_locate(m, 1234, 6, NULL) == NULL);
    }
    m_freem(m);                                 /* the tag goes with it */
    bsd_mbuf_stats(&total, &nfree);
    CHECK(total - nfree == total0 - nfree0);

    /* task queues: in the order queued, a second request is counted, a
     * task may queue another, a blocked queue waits */
    tq = taskqueue_create("test", M_NOWAIT, taskqueue_thread_enqueue, &tq);
    TASK_INIT(&t1, 0, task1, &t1);
    TASK_INIT(&t2, 0, task2, NULL);
    norder = 0;
    taskqueue_enqueue(tq, &t1);
    taskqueue_enqueue(tq, &t1);
    CHECK(norder == 0);
    bsd_run_pending();
    CHECK(strcmp(order, "2b") == 0);
    norder = 0;
    taskqueue_block(tq);
    taskqueue_enqueue(tq, &t2);
    bsd_run_pending();
    CHECK(norder == 0);
    taskqueue_drain(tq, &t2);                   /* "wait for it": it runs now */
    CHECK(strcmp(order, "b") == 0);
    taskqueue_unblock(tq);
    taskqueue_free(tq);

    /* callouts: after their time, in the order of their times, under their lock */
    mtx_init(&lock, "test", NULL, MTX_DEF);
    callout_init(&c1, 1);
    callout_init_mtx(&c2, &lock, 0);
    norder = 0;
    callout_reset(&c1, 5, timer, "x");
    callout_reset(&c2, 3, timer, "y");
    CHECK(callout_pending(&c1) && callout_active(&c1));
    bsd_tick(20);
    CHECK(norder == 0);
    bsd_tick(10);
    CHECK(strcmp(order, "y") == 0 && !callout_pending(&c2) && !mtx_owned(&lock));
    bsd_tick(40);
    CHECK(strcmp(order, "yx") == 0);
    callout_reset(&c1, 1, timer, "z");
    CHECK(callout_stop(&c1) == 1 && callout_stop(&c1) == -1);
    bsd_tick(100);
    CHECK(strcmp(order, "yx") == 0);
    mtx_lock(&lock);
    CHECK(mtx_owned(&lock));
    mtx_unlock(&lock);
    CHECK(!mtx_owned(&lock));

    return failures;
}

/* asks net80211 as wpa_supplicant's FreeBSD driver does: SIOCG80211 with a
 * struct ieee80211req. Returns how often the network ssid is in the scan
 * results, or -1 */
int bsd_selftest_scan(struct ieee80211vap *vap, const char *ssid)
{
    static uint8_t buf[8192];
    static struct ieee80211req ireq;
    const struct ieee80211req_scan_result *sr;
    size_t off;
    int found = 0, error;

    memset(&ireq, 0, sizeof(ireq));
    strlcpy(ireq.i_name, "wlan0", sizeof(ireq.i_name));
    ireq.i_type = IEEE80211_IOC_SCAN_RESULTS;
    ireq.i_data = buf;
    ireq.i_len = sizeof(buf);
    error = wlan_ioctl(vap, SIOCG80211, &ireq);
    if (error != 0) {
        printf("IEEE80211_IOC_SCAN_RESULTS: errno %d\n", error);
        return -1;
    }
    for (off = 0; off + sizeof(*sr) <= (size_t)ireq.i_len; off += sr->isr_len) {
        sr = (const struct ieee80211req_scan_result *)(buf + off);
        if (sr->isr_len == 0)
            break;
        printf("scan result: %s \"%.*s\" %u MHz\n", ether_sprintf(sr->isr_bssid),
            (int)sr->isr_ssid_len, (const char *)sr + sr->isr_ie_off, sr->isr_freq);
        if (sr->isr_ssid_len == strlen(ssid) &&
            memcmp((const uint8_t *)sr + sr->isr_ie_off, ssid, sr->isr_ssid_len) == 0)
            found++;
    }
    return found;
}

/* the driver's channel list, for a test that does not include net80211 */
int bsd_test_nchans(struct ieee80211com *ic)
{
    return ic->ic_nchans;
}

int bsd_test_chan(struct ieee80211com *ic, int i, int *passive)
{
    *passive = (ic->ic_channels[i].ic_flags & IEEE80211_CHAN_PASSIVE) != 0;
    return ic->ic_channels[i].ic_freq;
}

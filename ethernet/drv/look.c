/* look.c - see look.h */
#include "look.h"

static void copy_text(char *d, int size, const char *s)
{
    int i = 0;
    for (; s && s[i] && i < size - 1; i++)
        d[i] = s[i];
    d[i] = 0;
}

const char *look_stage_name(int stage)
{
    static const char *const names[LOOK_STAGES] = { "nothing", "identify", "attach", "start" };
    return stage >= 0 && stage < LOOK_STAGES ? names[stage] : "?";
}

/* ---- the report: plain text, no printf here */

static char *put(char *p, char *end, const char *s)
{
    while (*s && p < end)
        *p++ = *s++;
    *p = 0;
    return p;
}

static char *put_u(char *p, char *end, uint32_t v)
{
    char t[11];
    int n = 0;
    do {
        t[n++] = (char)('0' + v % 10);
        v /= 10;
    } while (v);
    while (n && p < end)
        *p++ = t[--n];
    *p = 0;
    return p;
}

static char *put_x(char *p, char *end, uint32_t v, int digits)
{
    while (digits-- && p < end)
        *p++ = "0123456789ABCDEF"[(v >> (digits * 4)) & 15];
    *p = 0;
    return p;
}

int look_report(const struct look *k, struct look_line *l, int max)
{
    int n = 0, i;
    char *p, *e;

#define LINE(nm) (n < max ? (copy_text(l[n].name, sizeof(l[n].name), nm), p = l[n].text, \
                             e = p + sizeof(l[n].text) - 1, *p = 0, n++, 1) : 0)
    if (LINE("Result")) {
        if (k->failed) {
            p = put(p, e, "FAILED at: ");
            p = put(p, e, look_stage_name(k->failed));
            p = put(p, e, ", error ");
            p = put_u(p, e, (uint32_t)k->error);
        } else if (k->stage == LOOK_START)
            p = put(p, e, "all stages done");
        else {
            p = put(p, e, "stopped after: ");
            p = put(p, e, look_stage_name(k->stage));
        }
    }
    if (LINE("Card")) {
        p = put(p, e, "PCI ");
        p = put_x(p, e, k->pci_vendor, 4);
        p = put(p, e, ":");
        p = put_x(p, e, k->pci_device, 4);
        p = put(p, e, " rev ");
        p = put_x(p, e, k->pci_rev, 2);
        p = put(p, e, ", subsystem ");
        p = put_x(p, e, k->pci_subvendor, 4);
        p = put(p, e, ":");
        p = put_x(p, e, k->pci_subsystem, 4);
    }
    if (LINE("Resources")) {
        p = put(p, e, "memory ");
        p = put_x(p, e, k->mem_phys, 8);
        p = put(p, e, " length ");
        p = put_x(p, e, k->mem_len, 5);
        p = put(p, e, ", IRQ ");
        p = put_u(p, e, k->irq);
    }
    if (k->stage >= LOOK_IDENT && LINE("Chip"))
        p = put(p, e, k->chip);
    if (k->stage >= LOOK_ATTACH) {
        if (LINE("Revision")) {
            p = put(p, e, "chip ");
            p = put_x(p, e, k->chip_rev, 4);
        }
        if (LINE("Address"))
            for (i = 0; i < 6; i++) {
                p = put_x(p, e, k->mac[i], 2);
                if (i < 5)
                    p = put(p, e, ":");
            }
        if (LINE("PHY")) {
            p = put(p, e, k->phy);
            p = put(p, e, ", OUI ");
            p = put_x(p, e, k->phy_oui, 6);
            p = put(p, e, " model ");
            p = put_x(p, e, k->phy_model, 2);
            p = put(p, e, " rev ");
            p = put_u(p, e, k->phy_rev);
        }
    }
    if (k->stage >= LOOK_ATTACH && k->supports[0] && LINE("Supports"))
        p = put(p, e, k->supports);
    /* standby: see the README for how to read these two */
    if (LINE("Starts"))
        p = put_u(p, e, k->starts);
    if (LINE("Power")) {
        p = put_u(p, e, k->sleeps);
        p = put(p, e, " sleeps, ");
        p = put_u(p, e, k->wakes);
        p = put(p, e, " wakes, ");
        p = put_u(p, e, k->recoveries);
        p = put(p, e, " recoveries");
    }
    (void)p;
    return n;
}

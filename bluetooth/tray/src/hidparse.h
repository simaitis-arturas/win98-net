/* hidparse.h - HID report descriptors (USB HID 1.11, section 6.2.2) and the
 * reports they describe. The descriptor of a Bluetooth mouse or keyboard is
 * read once by SDP; this turns it into a table of fields, and takes the
 * values of a field out of a report. No OS calls. Written from the
 * specification. */
#ifndef HIDPARSE_H
#define HIDPARSE_H
#include "btdefs.h"

#define HID_DESC_MAX    1024        /* bytes of a report descriptor we keep */
#define HID_MAX_FIELDS  48
#define HID_MAX_RANGES  8           /* usages or usage ranges of one field */
#define HID_MAX_REPORTS 24          /* (type, report ID) pairs */
#define HID_MAX_BITS    2048        /* longest report: 256 bytes */

#define HID_INPUT   1
#define HID_OUTPUT  2
#define HID_FEATURE 3

/* bits of a main item */
#define HID_F_CONST     0x01
#define HID_F_VARIABLE  0x02        /* one usage per element; else an array of usages */
#define HID_F_RELATIVE  0x04

/* a usage with its page: page << 16 | usage */
#define HID_USAGE(page, usage)  (((u32)(page) << 16) | (usage))
#define HID_PAGE(u)             ((u) >> 16)
#define HID_PAGE_DESKTOP    0x01
#define HID_PAGE_KEYBOARD   0x07
#define HID_PAGE_LED        0x08
#define HID_PAGE_BUTTON     0x09
#define HID_PAGE_CONSUMER   0x0C

struct hid_range {
    u32 lo, hi;
};

struct hid_field {
    u8 type;                        /* HID_INPUT, HID_OUTPUT, HID_FEATURE */
    u8 id;                          /* report ID; 0 when the device has none */
    u8 flags;                       /* HID_F_* */
    u8 size;                        /* bits of one element, 1..32 */
    u16 count;                      /* elements */
    u16 bit;                        /* where the first one starts, after the ID byte */
    int lmin, lmax;                 /* logical minimum and maximum */
    u32 app;                        /* usage of the application collection around it */
    u8 nranges;
    struct hid_range r[HID_MAX_RANGES];
};

struct hid_desc {
    int nfields;
    struct hid_field f[HID_MAX_FIELDS];
    int nreports;
    struct {
        u8 type, id;
        u16 bits;                   /* length of the report, without the ID byte */
    } rep[HID_MAX_REPORTS];
    u8 uses_ids;                    /* reports start with an ID byte */
    u8 has_mouse;                   /* relative X and Y */
    u8 has_keyboard;                /* keys of the keyboard page */
    u8 has_leds;                    /* an output report with the lock LEDs */
    u8 truncated;                   /* more fields or usages than we keep */
};

/* 0 when the descriptor was read to its end; -1 when it is broken or absurd
 * (items cut short, collections that do not close, reports longer than
 * HID_MAX_BITS). d is always left safe to use. */
int hid_parse(struct hid_desc *d, const u8 *p, unsigned n);

/* bytes of a report of this type and ID, without the ID byte; 0 if there is none */
unsigned hid_report_len(const struct hid_desc *d, unsigned type, unsigned id);

/* element i of a field, from a report without its ID byte. Returns 0 when
 * the report is too short to hold it. */
int hid_get(const struct hid_field *f, unsigned i, const u8 *rep, unsigned len, int *val);
/* puts element i of a field into a report */
void hid_put(const struct hid_field *f, unsigned i, u8 *rep, unsigned len, unsigned val);

/* the usage of element i of a variable field; 0 when it has none */
u32 hid_var_usage(const struct hid_field *f, unsigned i);
/* the usage an array field means by a value; 0 when it means none */
u32 hid_array_usage(const struct hid_field *f, int val);

/* The reports of HID boot protocol (Bluetooth HID 1.0, appendix B), as a
 * descriptor: keyboard in report 1, mouse in report 2. */
extern const u8 hid_boot_desc[];
extern const unsigned hid_boot_desc_len;

#endif

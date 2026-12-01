/* bsd_newbus.c - the device tree, the drivers' methods, resources and PCI
 * (see include/bsd_newbus.h; FreeBSD's kern/subr_bus.c and dev/pci/pci.c
 * are the models). For builds with BSD_NEWBUS: the Ethernet driver. */
#include "bsd_compat.h"
#include "port.h"

/* a device as device_add_child() makes it */
struct busdev {
    struct bsd_device d;            /* first: this is what a device_t points to */
    struct busdev *parent;
    struct busdev *children;        /* the first; the others through sibling */
    struct busdev *sibling;
    driver_t *driver;
    int fixed_driver;               /* set by device_set_driver(): not probed for */
    int attached;
    void *ivars;
    const char *desc;
    const char *wanted_name;        /* device_add_child()'s name, or NULL */
    void *regs;                     /* the card: its registers */
};
#define BUSDEV(dev)     ((struct busdev *)(void *)(dev))

/* ---- drivers */
#define NDRIVERS 8
static const struct bsd_driver_reg *drivers[NDRIVERS];
static int ndrivers;

void bsd_driver_add(const struct bsd_driver_reg *reg)
{
    int i;

    for (i = 0; i < ndrivers; i++)
        if (drivers[i] == reg)
            return;
    if (ndrivers == NDRIVERS)
        port_panic("bsd_driver_add: too many drivers");
    drivers[ndrivers++] = reg;
}

void (*bsd_device_method(device_t dev, const char *name))(void)
{
    const device_method_t *m;

    if (dev == NULL || BUSDEV(dev)->driver == NULL || BUSDEV(dev)->driver->methods == NULL)
        return NULL;
    for (m = BUSDEV(dev)->driver->methods; m->dm_name != NULL; m++)
        if (strcmp(m->dm_name, name) == 0)
            return m->dm_func;
    return NULL;
}

static int call_dev(device_t dev, const char *name, int otherwise)
{
    int (*f)(device_t) = (int (*)(device_t))bsd_device_method(dev, name);

    return f != NULL ? f(dev) : otherwise;
}

int BUS_READ_IVAR(device_t bus, device_t child, int which, uintptr_t *result)
{
    bus_read_ivar_t *f = (bus_read_ivar_t *)bsd_device_method(bus, "bus_read_ivar");

    return f != NULL ? f(bus, child, which, result) : ENOENT;
}

int BUS_WRITE_IVAR(device_t bus, device_t child, int which, uintptr_t value)
{
    bus_write_ivar_t *f = (bus_write_ivar_t *)bsd_device_method(bus, "bus_write_ivar");

    return f != NULL ? f(bus, child, which, value) : ENOENT;
}

/* ---- devices */
/* the driver of a device, its name and unit, a softc of the driver's size */
static int take_driver(struct busdev *b, driver_t *driver)
{
    struct busdev *s;
    int unit = 0;

    if (b->d.dv_softc != NULL) {
        bsd_free(b->d.dv_softc, M_DEVBUF);
        b->d.dv_softc = NULL;
    }
    b->driver = driver;
    if (driver == NULL) {
        b->d.dv_name = b->wanted_name != NULL ? b->wanted_name : "";
        return 0;
    }
    if (driver->size != 0) {
        b->d.dv_softc = bsd_malloc(driver->size, M_DEVBUF, M_NOWAIT | M_ZERO);
        if (b->d.dv_softc == NULL) {
            b->driver = NULL;
            return ENOMEM;
        }
    }
    /* the first unit that no sibling of this name has */
    for (s = b->parent != NULL ? b->parent->children : NULL; s != NULL; s = s->sibling)
        if (s != b && s->driver != NULL && strcmp(s->driver->name, driver->name) == 0 && s->d.dv_unit >= unit)
            unit = s->d.dv_unit + 1;
    b->d.dv_name = driver->name;
    b->d.dv_unit = unit;
    bsd_snprintf(b->d.dv_nameunit, sizeof(b->d.dv_nameunit), "%s%d", driver->name, unit);
    return 0;
}

device_t device_add_child(device_t parent, const char *name, int unit)
{
    struct busdev *b = bsd_malloc(sizeof(*b), M_DEVBUF, M_NOWAIT | M_ZERO), **link;

    if (b == NULL)
        return NULL;
    b->parent = BUSDEV(parent);
    b->wanted_name = name;
    b->d.dv_name = name != NULL ? name : "";
    b->d.dv_unit = unit < 0 ? 0 : unit;
    bsd_snprintf(b->d.dv_nameunit, sizeof(b->d.dv_nameunit), "%s%d", b->d.dv_name, b->d.dv_unit);
    if (b->parent != NULL) {
        for (link = &b->parent->children; *link != NULL; link = &(*link)->sibling)
            ;
        *link = b;                  /* at the end: children are probed in the order they were added */
    }
    return &b->d;
}

int device_set_driver(device_t dev, driver_t *driver)
{
    struct busdev *b = BUSDEV(dev);
    int error;

    if (b->attached)
        return EBUSY;
    error = take_driver(b, driver);
    b->fixed_driver = error == 0 && driver != NULL;
    return error;
}

/* finds the device's driver: 0, or ENXIO if no driver wants it */
int device_probe(device_t dev)
{
    struct busdev *b = BUSDEV(dev);
    driver_t *best = NULL;
    int best_pri = 0, pri, error, i;

    if (b->attached)
        return 0;
    if (b->fixed_driver)
        return call_dev(dev, "device_probe", 0) > 0 ? ENXIO : 0;
    /* every driver that says it attaches to this kind of parent is asked;
     * the one that answers closest to 0 gets the device */
    for (i = 0; i < ndrivers; i++) {
        if (b->parent == NULL || b->parent->driver == NULL ||
            strcmp(drivers[i]->dr_bus, b->parent->driver->name) != 0)
            continue;
        if (b->wanted_name != NULL && strcmp(b->wanted_name, drivers[i]->dr_driver->name) != 0)
            continue;
        if (take_driver(b, drivers[i]->dr_driver) != 0)
            continue;
        pri = call_dev(dev, "device_probe", ENXIO);
        if (pri <= 0 && (best == NULL || pri > best_pri)) {
            best = drivers[i]->dr_driver;
            best_pri = pri;
        }
    }
    take_driver(b, NULL);
    if (best == NULL)
        return ENXIO;
    error = take_driver(b, best);
    if (error != 0)
        return error;
    /* again, as FreeBSD does: the probe sets the description */
    (void)call_dev(dev, "device_probe", 0);
    return 0;
}

int device_attach(device_t dev)
{
    struct busdev *b = BUSDEV(dev);
    int error;

    if (b->attached)
        return 0;
    if (b->driver == NULL)
        return ENXIO;
    error = call_dev(dev, "device_attach", 0);
    if (error != 0) {
        bsd_printf("%s: attach returned %d\n", b->d.dv_nameunit, error);
        if (!b->fixed_driver)
            take_driver(b, NULL);
        return error;
    }
    b->attached = 1;
    return 0;
}

int device_probe_and_attach(device_t dev)
{
    int error = device_probe(dev);

    return error != 0 ? error : device_attach(dev);
}

int device_detach(device_t dev)
{
    struct busdev *b = BUSDEV(dev);
    int error;

    if (!b->attached)
        return 0;
    error = call_dev(dev, "device_detach", 0);
    if (error != 0)
        return error;
    b->attached = 0;
    return 0;
}

int device_delete_child(device_t parent, device_t child)
{
    struct busdev *p = BUSDEV(parent), *b = BUSDEV(child), **link;
    bus_child_deleted_t *deleted;
    int error;

    error = device_detach(child);
    if (error != 0)
        return error;
    while (b->children != NULL)
        if ((error = device_delete_child(child, &b->children->d)) != 0)
            return error;
    deleted = (bus_child_deleted_t *)bsd_device_method(parent, "bus_child_deleted");
    if (deleted != NULL)
        deleted(parent, child);
    if (p != NULL)
        for (link = &p->children; *link != NULL; link = &(*link)->sibling)
            if (*link == b) {
                *link = b->sibling;
                break;
            }
    if (b->d.dv_softc != NULL)
        bsd_free(b->d.dv_softc, M_DEVBUF);
    bsd_free(b, M_DEVBUF);
    return 0;
}

device_t device_get_parent(device_t dev)
{
    return BUSDEV(dev)->parent != NULL ? &BUSDEV(dev)->parent->d : NULL;
}

int device_get_children(device_t dev, device_t **listp, int *countp)
{
    struct busdev *c;
    device_t *list;
    int count = 0;

    for (c = BUSDEV(dev)->children; c != NULL; c = c->sibling)
        count++;
    list = bsd_malloc((size_t)count * sizeof(*list), M_TEMP, M_NOWAIT | M_ZERO);
    if (list == NULL)
        return ENOMEM;
    count = 0;
    for (c = BUSDEV(dev)->children; c != NULL; c = c->sibling)
        list[count++] = &c->d;
    *listp = list;
    *countp = count;
    return 0;
}

void *device_get_ivars(device_t dev)
{
    return BUSDEV(dev)->ivars;
}

void device_set_ivars(device_t dev, void *ivars)
{
    BUSDEV(dev)->ivars = ivars;
}

int bsd_device_is_attached(device_t dev)
{
    return BUSDEV(dev)->attached;
}

void bsd_device_set_desc(device_t dev, const char *desc)
{
    BUSDEV(dev)->desc = desc;
}

const char *device_get_desc(device_t dev)
{
    return BUSDEV(dev)->desc;
}

void bus_attach_children(device_t dev)
{
    struct busdev *c;

    /* an attach may add children, behind the one that is being attached */
    for (c = BUSDEV(dev)->children; c != NULL; c = c->sibling)
        if (!c->attached)
            (void)device_probe_and_attach(&c->d);
}

int bus_generic_detach(device_t dev)
{
    struct busdev *b = BUSDEV(dev);
    int error;

    while (b->children != NULL)
        if ((error = device_delete_child(dev, &b->children->d)) != 0)
            return error;
    return 0;
}

int bus_generic_shutdown(device_t dev)
{
    struct busdev *c;

    for (c = BUSDEV(dev)->children; c != NULL; c = c->sibling)
        (void)call_dev(&c->d, "device_shutdown", 0);
    return 0;
}

int DEVICE_SUSPEND(device_t dev)
{
    return BUSDEV(dev)->attached ? call_dev(dev, "device_suspend", 0) : 0;
}

int DEVICE_RESUME(device_t dev)
{
    return BUSDEV(dev)->attached ? call_dev(dev, "device_resume", 0) : 0;
}

/* ---- resources */
/* the card a device belongs to: itself or the nearest one above it that has registers */
static struct busdev *card_of(device_t dev)
{
    struct busdev *b = BUSDEV(dev);

    while (b != NULL && b->regs == NULL)
        b = b->parent;
    return b;
}

void bus_release_resources(device_t dev, const struct resource_spec *rs, struct resource **res)
{
    int i;

    for (i = 0; rs[i].type != -1; i++)
        if (res[i] != NULL) {
            bsd_free(res[i], M_DEVBUF);
            res[i] = NULL;
        }
}

int bus_alloc_resources(device_t dev, struct resource_spec *rs, struct resource **res)
{
    struct busdev *card = card_of(dev);
    int i;

    for (i = 0; rs[i].type != -1; i++)
        res[i] = NULL;
    for (i = 0; rs[i].type != -1; i++) {
        int have = card != NULL &&
            ((rs[i].type == SYS_RES_MEMORY && rs[i].rid == 0x10) ||     /* PCIR_BAR(0) */
             (rs[i].type == SYS_RES_IRQ && rs[i].rid == 0));

        if (have)
            res[i] = bsd_malloc(sizeof(**res), M_DEVBUF, M_NOWAIT | M_ZERO);
        if (res[i] == NULL) {
            if (have || !(rs[i].flags & RF_OPTIONAL)) {
                bus_release_resources(dev, rs, res);
                return ENXIO;
            }
            continue;
        }
        res[i]->r_type = rs[i].type;
        res[i]->r_rid = rs[i].rid;
        res[i]->r_regs = rs[i].type == SYS_RES_MEMORY ? card->regs : NULL;
    }
    return 0;
}

struct intr_cookie {
    driver_filter_t *filter;
    driver_intr_t *handler;
    void *arg;
};

int bus_setup_intr(device_t dev, struct resource *r, int flags, driver_filter_t *filter,
    driver_intr_t *handler, void *arg, void **cookiep)
{
    struct intr_cookie *c = bsd_malloc(sizeof(*c), M_DEVBUF, M_NOWAIT | M_ZERO);

    if (c == NULL)
        return ENOMEM;
    c->filter = filter;
    c->handler = handler;
    c->arg = arg;
    *cookiep = c;
    return 0;
}

int bus_teardown_intr(device_t dev, struct resource *r, void *cookie)
{
    bsd_free(cookie, M_DEVBUF);
    return 0;
}

/* ---- PCI */
static driver_t pci_driver = { "pci", NULL, 0 };
static struct busdev *pci_bus;

device_t bsd_pci_add_card(void *regs)
{
    device_t dev;

    if (pci_bus == NULL) {
        device_t bus = device_add_child(NULL, "pci", 0);

        if (bus == NULL)
            return NULL;
        pci_bus = BUSDEV(bus);
        pci_bus->driver = &pci_driver;
        pci_bus->attached = 1;
    }
    dev = device_add_child(&pci_bus->d, NULL, DEVICE_UNIT_ANY);
    if (dev != NULL)
        BUSDEV(dev)->regs = regs;
    return dev;
}

void bsd_pci_remove_card(device_t dev)
{
    if (dev == NULL || pci_bus == NULL)
        return;
    (void)device_delete_child(&pci_bus->d, dev);
    if (pci_bus->children == NULL) {
        bsd_free(pci_bus, M_DEVBUF);
        pci_bus = NULL;
    }
}

uint32_t pci_read_config(device_t dev, int reg, int width)
{
    uint8_t b[4] = { 0xff, 0xff, 0xff, 0xff };

    if (width != 1 && width != 2 && width != 4)
        return 0xffffffffU;
    (void)port_pci_read(bsd_os, (unsigned)reg, b, (unsigned)width);
    return width == 1 ? b[0] : width == 2 ? le16dec(b) : le32dec(b);
}

void pci_write_config(device_t dev, int reg, uint32_t val, int width)
{
    uint8_t b[4];

    if (width != 1 && width != 2 && width != 4)
        return;
    le32enc(b, val);
    (void)port_pci_write(bsd_os, (unsigned)reg, b, (unsigned)width);
}

/* the capability list, as FreeBSD's pci_find_cap_method() walks it */
int pci_find_cap(device_t dev, int capability, int *capreg)
{
    uint8_t ptr;
    int n;

    if (!(pci_read_config(dev, 0x06, 2) & 0x0010))      /* PCIR_STATUS, PCIM_STATUS_CAPPRESENT */
        return ENXIO;
    ptr = (uint8_t)pci_read_config(dev, 0x34, 1);       /* PCIR_CAP_PTR */
    for (n = 0; ptr != 0 && ptr != 0xff && n < 48; n++) {
        if (pci_read_config(dev, ptr, 1) == (uint32_t)capability) {
            if (capreg != NULL)
                *capreg = ptr;
            return 0;
        }
        ptr = (uint8_t)pci_read_config(dev, ptr + 1, 1);
    }
    return ENOENT;
}

int pci_enable_busmaster(device_t dev)
{
    uint16_t cmd = (uint16_t)pci_read_config(dev, 0x04, 2);     /* PCIR_COMMAND */

    if (!(cmd & 0x0004))                                        /* PCIM_CMD_BUSMASTEREN */
        pci_write_config(dev, 0x04, cmd | 0x0004, 2);
    return 0;
}

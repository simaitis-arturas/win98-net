/* bsd_newbus.h - FreeBSD's device tree ("newbus"), its drivers with their
 * tables of methods, a device's resources, and PCI: for a driver that is
 * imported with its own probe and attach functions and with child devices
 * (alc with its miibus and PHY). Included by bsd_compat.h when the build
 * defines BSD_NEWBUS; the functions are in bsd_newbus.c.
 *
 * The Wi-Fi driver is built without it: there the glue calls the driver's
 * attach function itself and a device is only a name and a softc.
 *
 * There is one card. Its registers are mapped by the caller, its interrupt
 * is connected by the caller; "allocating" them here only hands out what
 * bsd_pci_add_card() was given. */
#ifndef BSD_NEWBUS_H
#define BSD_NEWBUS_H

/* ---- drivers and their methods (kobj): a method is found by its name */
typedef struct bsd_devmethod {
    const char *dm_name;            /* "device_attach", "miibus_readreg" ... */
    void (*dm_func)(void);
} device_method_t;
#define DEVMETHOD(name, func)   { #name, (void (*)(void))(func) }
#define DEVMETHOD_END           { NULL, NULL }
typedef struct bsd_driver {
    const char *name;
    device_method_t *methods;
    size_t size;                    /* of the softc */
} driver_t;
#define DEFINE_CLASS_0(name, classvar, methods, size) \
    driver_t classvar = { #name, methods, size }
#define DECLARE_CLASS(name)     extern driver_t name
/* "this driver attaches to devices on that bus". There is no loader that
 * would collect these: each leaves a global, and the glue of the card's
 * driver hands them to bsd_driver_add(), one by one (the build checks that
 * it names them all) */
struct bsd_driver_reg {
    const char *dr_bus;             /* the parent's driver: "pci", "alc", "miibus" */
    driver_t *dr_driver;
};
#define DRIVER_MODULE(name, busname, driver, evh, arg) \
    extern const struct bsd_driver_reg bsd_driver_##name##_on_##busname; \
    const struct bsd_driver_reg bsd_driver_##name##_on_##busname = { #busname, &driver }
void bsd_driver_add(const struct bsd_driver_reg *);
/* the function a device's driver has for a method; NULL if it has none
 * (FreeBSD then calls a default that does nothing or says ENXIO) */
void (*bsd_device_method(device_t dev, const char *name))(void);

typedef int device_probe_t(device_t);
typedef int device_attach_t(device_t);
typedef int device_detach_t(device_t);
typedef int device_shutdown_t(device_t);
typedef int device_suspend_t(device_t);
typedef int device_resume_t(device_t);
typedef void bus_child_deleted_t(device_t, device_t);
typedef int bus_child_location_t(device_t, device_t, struct sbuf *);
typedef int bus_child_pnpinfo_t(device_t, device_t, struct sbuf *);
typedef void bus_hinted_child_t(device_t, const char *, int);
typedef int bus_print_child_t(device_t, device_t);
typedef int bus_read_ivar_t(device_t, device_t, int, uintptr_t *);
typedef int bus_write_ivar_t(device_t, device_t, int, uintptr_t);

#define BUS_PROBE_SPECIFIC      0
#define BUS_PROBE_VENDOR        (-10)
#define BUS_PROBE_DEFAULT       (-20)
#define BUS_PROBE_LOW_PRIORITY  (-40)
#define BUS_PROBE_GENERIC       (-100)
#define BUS_PROBE_NOWILDCARD    (-2000000000)
#define DEVICE_UNIT_ANY         (-1)
#define BUS_IVARS_PRIVATE       10000

/* ---- devices. A device made here is a struct bsd_device with more behind
 * it (bsd_newbus.c); device_get_softc() and the names work as for any */
device_t device_add_child(device_t parent, const char *name, int unit);
int device_delete_child(device_t parent, device_t child);   /* detaches it first */
int device_set_driver(device_t dev, driver_t *driver);
/* device_probe(): finds the driver that wants the device (0, or ENXIO);
 * device_attach(): the driver's attach; or both in one */
int device_probe(device_t dev);
int device_attach(device_t dev);
int device_probe_and_attach(device_t dev);
int device_detach(device_t dev);
device_t device_get_parent(device_t dev);
/* the list is from malloc(M_TEMP): the caller frees it */
int device_get_children(device_t dev, device_t **list, int *count);
void *device_get_ivars(device_t dev);
void device_set_ivars(device_t dev, void *ivars);
int bsd_device_is_attached(device_t dev);
void bsd_device_set_desc(device_t dev, const char *desc);
const char *device_get_desc(device_t dev);
#undef device_is_attached
#undef device_set_desc
#define device_is_attached(dev)     bsd_device_is_attached(dev)
#define device_set_desc(dev, d)     bsd_device_set_desc(dev, d)
/* probes and attaches the children that are not attached yet */
void bus_attach_children(device_t dev);
#define bus_generic_attach(dev)     (bus_attach_children(dev), 0)
/* detaches and deletes all children */
int bus_generic_detach(device_t dev);
int bus_generic_shutdown(device_t dev);
/* The system goes to standby and comes back: the driver's device_suspend
 * and device_resume methods, as FreeBSD's bus code calls them for an
 * attached device (0 if the driver has none). What that code does besides
 * for a PCI card, keeping its configuration header and putting it back
 * before the resume, is bsd_pcicfg_save() and bsd_pcicfg_restore()
 * (../bsd_hooks.h), called by the driver's top */
int DEVICE_SUSPEND(device_t dev);
int DEVICE_RESUME(device_t dev);
#define bus_enumerate_hinted_children(dev)  do { } while (0)    /* STUB: no hints name children */
#define bus_print_child_header(dev, child)  0
#define bus_print_child_footer(dev, child)  0
#define bus_topo_assert()           do { } while (0)
#define bus_topo_lock()             do { } while (0)
#define bus_topo_unlock()           do { } while (0)
int BUS_READ_IVAR(device_t bus, device_t child, int which, uintptr_t *result);
int BUS_WRITE_IVAR(device_t bus, device_t child, int which, uintptr_t value);
#define __BUS_ACCESSOR(varp, var, ivarp, ivar, type) \
static __inline type varp##_get_##var(device_t dev) \
{ \
    uintptr_t v = 0; \
    int e = BUS_READ_IVAR(device_get_parent(dev), dev, ivarp##_IVAR_##ivar, &v); \
    KASSERT(e == 0, ("%s: no such ivar", __func__)); \
    (void)e; \
    return (type)v; \
} \
static __inline void varp##_set_##var(device_t dev, type t) \
{ \
    (void)BUS_WRITE_IVAR(device_get_parent(dev), dev, ivarp##_IVAR_##ivar, (uintptr_t)t); \
}

/* ---- resources: the card's registers and its interrupt line */
struct resource {
    int r_type, r_rid;
    void *r_regs;                   /* SYS_RES_MEMORY: where the registers are mapped */
};
struct resource_spec {
    int type;
    int rid;
    int flags;
};
#define SYS_RES_IRQ     1
#define SYS_RES_MEMORY  3
#define SYS_RES_IOPORT  4
#define RF_ALLOCATED    0x0001
#define RF_ACTIVE       0x0002
#define RF_SHAREABLE    0x0004
#define RF_OPTIONAL     0x0080
/* memory: the first BAR, as mapped by the caller. An interrupt: rid 0, the
 * card's line (the caller connects it); any other rid would be an MSI
 * message, and there are none. All or nothing, as FreeBSD's */
int bus_alloc_resources(device_t dev, struct resource_spec *rs, struct resource **res);
void bus_release_resources(device_t dev, const struct resource_spec *rs, struct resource **res);
/* registers, 32 and 16 bits wide: the driver's port.h */
uint32_t port_reg_read(void *regs, unsigned reg);
void port_reg_write(void *regs, unsigned reg, uint32_t val);
uint16_t port_reg_read16(void *regs, unsigned reg);
void port_reg_write16(void *regs, unsigned reg, uint16_t val);
#define bus_read_4(r, o)        port_reg_read((r)->r_regs, (o))
#define bus_write_4(r, o, v)    port_reg_write((r)->r_regs, (o), (v))
#define bus_read_2(r, o)        port_reg_read16((r)->r_regs, (o))
#define bus_write_2(r, o, v)    port_reg_write16((r)->r_regs, (o), (uint16_t)(v))

/* ---- the interrupt. The handler is kept, not called: an interrupt
 * handler of the system this runs on may do very little, and what FreeBSD's
 * does (queue a task) is not safe there. The card's glue does the handler's
 * register work itself and the rest later; see ethernet/drv/alc_glue.c */
typedef int driver_filter_t(void *);
typedef void driver_intr_t(void *);
#define FILTER_STRAY            0x01
#define FILTER_HANDLED          0x02
#define FILTER_SCHEDULE_THREAD  0x04
#define INTR_TYPE_NET   4
#define INTR_MPSAFE     512
int bus_setup_intr(device_t dev, struct resource *r, int flags, driver_filter_t *filter,
    driver_intr_t *handler, void *arg, void **cookiep);
int bus_teardown_intr(device_t dev, struct resource *r, void *cookie);

/* ---- PCI. The card's configuration space is read and written through
 * port_pci_read()/port_pci_write() (the driver's port.h) */
int port_pci_read(void *os, unsigned off, void *buf, unsigned len);
int port_pci_write(void *os, unsigned off, const void *buf, unsigned len);
/* the one card: a device on a bus "pci", whose first BAR is mapped at regs.
 * device_probe_and_attach() then finds its driver among those added.
 * bsd_pci_remove_card() detaches it and deletes it */
device_t bsd_pci_add_card(void *regs);
void bsd_pci_remove_card(device_t dev);
uint32_t pci_read_config(device_t dev, int reg, int width);
void pci_write_config(device_t dev, int reg, uint32_t val, int width);
#define pci_get_vendor(dev)     ((uint16_t)pci_read_config(dev, 0x00, 2))
#define pci_get_device(dev)     ((uint16_t)pci_read_config(dev, 0x02, 2))
#define pci_get_revid(dev)      ((uint8_t)pci_read_config(dev, 0x08, 1))
#define pci_get_subvendor(dev)  ((uint16_t)pci_read_config(dev, 0x2c, 2))
#define pci_get_subdevice(dev)  ((uint16_t)pci_read_config(dev, 0x2e, 2))
/* 0 and the capability's offset, or ENOENT */
int pci_find_cap(device_t dev, int capability, int *capreg);
/* sets "bus master" in the command register if it is not set */
int pci_enable_busmaster(device_t dev);
/* STUB: no MSI and no MSI-X: the card's own interrupt line (INTx) only */
#define pci_msi_count(dev)          0
#define pci_msix_count(dev)         0
#define pci_alloc_msi(dev, count)   (ENXIO)
#define pci_alloc_msix(dev, count)  (ENXIO)
#define pci_release_msi(dev)        0
/* STUB: no power management: a driver that asks is told the card has none,
 * and so offers no wake-on-LAN. At standby alc's suspend then turns every
 * kind of wake-up off in the chip and powers the PHY down, and asks for no
 * PME */
#define pci_has_pm(dev)             0
#define pci_enable_pme(dev)         do { } while (0)
#define pci_clear_pme(dev)          do { } while (0)

#endif

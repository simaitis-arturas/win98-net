/* miibus_if.h - the methods a network driver and its PHYs call each other
 * by (FreeBSD generates this file from dev/mii/miibus_if.m). Each one looks
 * the method up in the driver of the device it is given; a driver that
 * does not have it is not called (FreeBSD's default says ENXIO). */
#ifndef BSD_MIIBUS_IF_H
#define BSD_MIIBUS_IF_H
#include "bsd_compat.h"

typedef int miibus_readreg_t(device_t dev, int phy, int reg);
typedef int miibus_writereg_t(device_t dev, int phy, int reg, int val);
typedef void miibus_statchg_t(device_t dev);
typedef void miibus_linkchg_t(device_t dev);
typedef void miibus_mediainit_t(device_t dev);

static __inline int MIIBUS_READREG(device_t dev, int phy, int reg)
{
    miibus_readreg_t *f = (miibus_readreg_t *)bsd_device_method(dev, "miibus_readreg");

    return f != NULL ? f(dev, phy, reg) : ENXIO;
}

static __inline int MIIBUS_WRITEREG(device_t dev, int phy, int reg, int val)
{
    miibus_writereg_t *f = (miibus_writereg_t *)bsd_device_method(dev, "miibus_writereg");

    return f != NULL ? f(dev, phy, reg, val) : ENXIO;
}

static __inline void MIIBUS_STATCHG(device_t dev)
{
    miibus_statchg_t *f = (miibus_statchg_t *)bsd_device_method(dev, "miibus_statchg");

    if (f != NULL)
        f(dev);
}

static __inline void MIIBUS_LINKCHG(device_t dev)
{
    miibus_linkchg_t *f = (miibus_linkchg_t *)bsd_device_method(dev, "miibus_linkchg");

    if (f != NULL)
        f(dev);
}

static __inline void MIIBUS_MEDIAINIT(device_t dev)
{
    miibus_mediainit_t *f = (miibus_mediainit_t *)bsd_device_method(dev, "miibus_mediainit");

    if (f != NULL)
        f(dev);
}

#endif

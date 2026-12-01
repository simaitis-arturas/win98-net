#include "bsd_compat.h"
#define EVL_VLID_MASK           0x0FFF
#define EVL_VLANOFTAG(tag)      ((tag) & EVL_VLID_MASK)
#define EVL_PRIOFTAG(tag)       (((tag) >> 13) & 7)

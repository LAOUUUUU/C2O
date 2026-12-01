/* Driver registry. Drivers are C++ classes (kernel/drivers); each one
 * registers itself from a global constructor and is started when the
 * device tree has a node matching its compatible string. */
#ifndef C2O_DRIVER_H
#define C2O_DRIVER_H
#include "fdt.h"
#ifdef __cplusplus
extern "C" {
#endif
int drivers_probe(const struct fdt *f);   /* returns devices started */
int driver_count(void);
#ifdef __cplusplus
}

class Driver {
public:
    // Lower order starts first: console 0, interrupt controller 10, timer 20.
    Driver(const char *name, const char *compatible, int order = 50);
    virtual int start(const struct fdt *f, int node) = 0;
    const char *name;
    const char *compatible;
    int order;
    Driver *next;
protected:
    ~Driver() = default;
};
#endif
#endif

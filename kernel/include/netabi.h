/* Between the system calls' structures and the network core's (N1, decision
 * 034): addresses, errors, interface names and the c2o.net= boot option.
 * Pure, host-tested (tests/host/net/test_netabi.c). Our own code. */
#ifndef C2O_NETABI_H
#define C2O_NETABI_H
#include <stddef.h>
#include <stdint.h>
#include "c2o_abi.h"
#include "net.h"

/* A NET_E* error (or NET_OK) as a C2O_E* one. */
int netabi_err(int e);
/* An address from a program (its len bytes are in *a if len is right): 0,
 * C2O_EINVAL or C2O_EAFNOSUPPORT. */
int netabi_addr_in(const struct c2o_sockaddr *a, uint64_t len, struct net_addr *out, uint16_t *port);
void netabi_addr_out(const struct net_addr *a, uint16_t port, struct c2o_sockaddr *out);
/* May one more socket be made? max: how many there can be; all are open;
 * proc of them made by this process, user by its user without NET_ADMIN;
 * admin: the caller holds NET_ADMIN. */
int netabi_sock_ok(unsigned max, unsigned all, unsigned proc, unsigned user, int admin);
/* "lo0" for ifindex 1, "net0" for 2, ... (at most 8 interfaces). */
void netabi_ifname(int ifindex, char out[16]);

/* c2o.net=<address>/<prefix>[,<gateway>] among the boot arguments (len
 * bytes, NUL terminated or not): 1 and the values (gateway 0: none), 0 if
 * the option isn't there, -1 if it can't be read. */
struct netabi_boot {
    uint32_t addr, gateway;
    unsigned prefix;
};
int netabi_boot_option(const char *args, uint32_t len, struct netabi_boot *out);
#endif

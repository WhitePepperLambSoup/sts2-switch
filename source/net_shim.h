/* net_shim.h -- UDP for the engine; see net_shim.c.
 *
 * MIT license; see LICENSE. */

#ifndef NET_SHIM_H
#define NET_SHIM_H

#include <stddef.h>
#include <sys/types.h>

// For the import table: bionic's numbers and structures in, bionic's out.
int     net_socket(int family, int type, int protocol);
int     net_bind(int fd, const void *addr, unsigned len);
int     net_connect(int fd, const void *addr, unsigned len);
int     net_getsockname(int fd, void *addr, unsigned *len);
ssize_t net_send(int fd, const void *p, size_t n, int flags);
ssize_t net_sendto(int fd, const void *p, size_t n, int flags, const void *addr, unsigned len);
ssize_t net_recv(int fd, void *p, size_t n, int flags);
ssize_t net_recvfrom(int fd, void *p, size_t n, int flags, void *addr, unsigned *len);
int     net_setsockopt(int fd, int level, int name, const void *v, unsigned n);
int     net_getsockopt(int fd, int level, int name, void *v, unsigned *n);
int     net_poll(void *fds, unsigned long n, int timeout);

// For the shims of close(), fcntl() and ioctl(), once net_is_socket() said yes.
int net_is_socket(int fd);
int net_close(int fd);
int net_fcntl(int fd, int cmd, long arg);
int net_ioctl(int fd, unsigned request, void *arg);

// Before the C# side starts.
void net_publish_api(void);

#endif

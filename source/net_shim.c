/* net_shim.c -- UDP for the engine, over the console's BSD sockets.
 *
 * Without Steam the game plays multiplayer over ENet, which is one UDP socket, and
 * patches/STS2Switch/LanPatches.cs looks for games on the network with another. So
 * this is IPv4 and UDP and nothing else: asked for IPv6 the engine falls back to
 * IPv4 by itself, and a refused TCP socket is what everything else here already
 * lives with.
 *
 * The engine was built against bionic, the console speaks BSD. The calls are the
 * same, the numbers in them are not:
 *
 *                      bionic                 BSD
 *   sockaddr           u16 family             u8 length, u8 family
 *   SOL_SOCKET         1                      0xffff, and other option numbers
 *   O_NONBLOCK         0x800                  0x4000
 *   MSG_DONTWAIT       0x40                   0x80
 *
 * The socket service is started by the first socket, so it costs a game played
 * alone neither memory nor time.
 *
 * Every call that leaves the wrapper goes through one of the nxnet_ functions.
 * tools/armhost replaces exactly those, which is how two copies of the real game
 * play against each other on a PC.
 *
 * MIT license; see LICENSE. */

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <unistd.h>
#include <switch.h>

#include "net_shim.h"
#include "util.h"

#define SEAM __attribute__((noinline))

// ---------------------------------------------------------------------------
// the console's side
// ---------------------------------------------------------------------------

SEAM int nxnet_up(void) {
  // No TCP, so those buffers are as small as the service accepts. A round of the
  // game is a few packets of a few hundred bytes; a joining player gets the whole
  // run at once, cut into 1.4 KB pieces, and that is what the 64 KB are for.
  static const SocketInitConfig cfg = {
    .tcp_tx_buf_size     = 0x1000,
    .tcp_rx_buf_size     = 0x1000,
    .tcp_tx_buf_max_size = 0,
    .tcp_rx_buf_max_size = 0,
    .udp_tx_buf_size     = 0x10000,
    .udp_rx_buf_size     = 0x10000,
    .sb_efficiency       = 4,
    .num_bsd_sessions    = 3,
    .bsd_service_type    = BsdServiceType_User,
  };
  Result rc = socketInitialize(&cfg);
  if (R_FAILED(rc)) {
    debugPrintf("[net] socketInitialize: 0x%x\n", rc);
    return 0;
  }
  return 1;
}
SEAM int nxnet_socket(void) { return socket(AF_INET, SOCK_DGRAM, 0); }
SEAM int nxnet_close(int fd) { return close(fd); }
SEAM int nxnet_bind(int fd, const struct sockaddr_in *a) { return bind(fd, (const struct sockaddr *)a, sizeof(*a)); }
SEAM int nxnet_connect(int fd, const struct sockaddr_in *a) { return connect(fd, (const struct sockaddr *)a, sizeof(*a)); }
SEAM int nxnet_getsockname(int fd, struct sockaddr_in *a) { socklen_t n = sizeof(*a); return getsockname(fd, (struct sockaddr *)a, &n); }
SEAM ssize_t nxnet_sendto(int fd, const void *p, size_t n, int flags, const struct sockaddr_in *a) {
  return sendto(fd, p, n, flags, (const struct sockaddr *)a, a ? sizeof(*a) : 0);
}
SEAM ssize_t nxnet_recvfrom(int fd, void *p, size_t n, int flags, struct sockaddr_in *a) {
  socklen_t len = sizeof(*a);
  return recvfrom(fd, p, n, flags, (struct sockaddr *)a, &len);
}
SEAM int nxnet_setsockopt(int fd, int level, int name, const void *v, unsigned n) { return setsockopt(fd, level, name, v, n); }
SEAM int nxnet_getsockopt(int fd, int level, int name, void *v, unsigned *n) { return getsockopt(fd, level, name, v, (socklen_t *)n); }
SEAM int nxnet_blocking(int fd, int blocking) {
  const int f = fcntl(fd, F_GETFL, 0);
  if (f < 0) return -1;
  return fcntl(fd, F_SETFL, blocking ? f & ~O_NONBLOCK : f | O_NONBLOCK);
}
SEAM int nxnet_pending(int fd, int *bytes) { return ioctl(fd, FIONREAD, bytes); }
SEAM int nxnet_poll(struct pollfd *p, unsigned n, int timeout) { return poll(p, n, timeout); }

// Address and mask in network byte order, 0 when the console is not on a network.
SEAM int nxnet_address(uint32_t *ip, uint32_t *mask) {
  static int up;
  uint32_t gateway, dns1, dns2;
  if (!up && R_FAILED(nifmInitialize(NifmServiceType_User))) return 0;
  up = 1;
  return R_SUCCEEDED(nifmGetCurrentIpConfigInfo(ip, mask, &gateway, &dns1, &dns2)) && *ip;
}

// The name of the console user: the one the game was started with, or else the one
// who played last.
SEAM int nxnet_player_name(char *out, size_t size) {
  AccountUid uid = {0};
  AccountProfile profile;
  AccountProfileBase base;
  int ok = 0;
  if (R_FAILED(accountInitialize(AccountServiceType_Application))) return 0;
  if (R_FAILED(accountGetPreselectedUser(&uid)) || !accountUidIsValid(&uid))
    if (R_FAILED(accountGetLastOpenedUser(&uid)) || !accountUidIsValid(&uid)) {
      s32 n = 0;
      accountListAllUsers(&uid, 1, &n);
    }
  if (accountUidIsValid(&uid) && R_SUCCEEDED(accountGetProfile(&profile, uid))) {
    if (R_SUCCEEDED(accountProfileGet(&profile, NULL, &base))) {
      base.nickname[sizeof(base.nickname) - 1] = 0;
      snprintf(out, size, "%s", base.nickname);
      ok = out[0] != 0;
    }
    accountProfileClose(&profile);
  }
  accountExit();
  return ok;
}

// A number that is the same every time on this console and different on every other.
// The user accounts' ids are random, and the first account stays the first.
SEAM uint64_t nxnet_device(void) {
  AccountUid uid = {0};
  s32 n = 0;
  if (R_FAILED(accountInitialize(AccountServiceType_Application))) return 0;
  accountListAllUsers(&uid, 1, &n);
  accountExit();
  return n > 0 ? (uid.uid[0] ^ uid.uid[1]) * 0x9E3779B97F4A7C15ull >> 1 : 0;
}

// The other player may think for longer than the console waits before it sleeps,
// and a sleeping console is a lost connection.
SEAM void nxnet_stay_awake(int on) { appletSetAutoSleepDisabled(on != 0); }

// ---------------------------------------------------------------------------
// which descriptors are sockets
// ---------------------------------------------------------------------------

// Files and sockets share newlib's numbers, and close(), fcntl() and ioctl() have
// shims of their own for files.
static atomic_uchar s_socket[1024], s_nonblocking[1024];

int net_is_socket(int fd) { return fd >= 0 && fd < 1024 && atomic_load(&s_socket[fd]); }

static int start(void) {
  static Mutex lock;
  static int up;
  mutexLock(&lock);
  if (!up) {
    up = nxnet_up();
    debugPrintf("[net] sockets %s\n", up ? "up" : "not available");
  }
  const int ok = up;
  mutexUnlock(&lock);
  return ok;
}

// ---------------------------------------------------------------------------
// bionic's side
// ---------------------------------------------------------------------------

#define B_AF_INET        2
#define B_SOCK_DGRAM     2
#define B_SOCK_TYPE      0xf
#define B_SOCK_NONBLOCK  0x800
#define B_SOL_SOCKET     1
#define B_O_NONBLOCK     0x800
#define B_O_RDWR         2
#define B_MSG_PEEK       0x2
#define B_MSG_DONTWAIT   0x40

typedef struct { uint16_t family, port; uint32_t addr; uint8_t zero[8]; } BionicAddr;

static int from_bionic(const void *p, unsigned len, struct sockaddr_in *out) {
  const BionicAddr *b = p;
  if (!b || len < sizeof(*b) || b->family != B_AF_INET) { errno = EAFNOSUPPORT; return -1; }
  memset(out, 0, sizeof(*out));
  out->sin_len = sizeof(*out);
  out->sin_family = AF_INET;
  out->sin_port = b->port;
  out->sin_addr.s_addr = b->addr;
  return 0;
}

static void to_bionic(const struct sockaddr_in *a, void *p, unsigned *len) {
  if (!p || !len) return;
  const BionicAddr b = { B_AF_INET, a->sin_port, a->sin_addr.s_addr, {0} };
  memcpy(p, &b, *len < sizeof(b) ? *len : sizeof(b));
  *len = sizeof(b);
}

static int flags_from_bionic(int f) {
  // Everything else only says not to raise SIGPIPE, and there are no signals.
  return (f & B_MSG_PEEK ? MSG_PEEK : 0) | (f & B_MSG_DONTWAIT ? MSG_DONTWAIT : 0);
}

int net_socket(int family, int type, int protocol) {
  (void)protocol;
  if (family != B_AF_INET || (type & B_SOCK_TYPE) != B_SOCK_DGRAM) { errno = EAFNOSUPPORT; return -1; }
  if (!start()) { errno = ENETDOWN; return -1; }
  const int fd = nxnet_socket();
  if (fd < 0) return -1;
  if (fd >= 1024) { nxnet_close(fd); errno = EMFILE; return -1; }
  atomic_store(&s_nonblocking[fd], (type & B_SOCK_NONBLOCK) != 0);
  atomic_store(&s_socket[fd], 1);
  if (type & B_SOCK_NONBLOCK) nxnet_blocking(fd, 0);
  return fd;
}

int net_close(int fd) {
  atomic_store(&s_socket[fd], 0);
  return nxnet_close(fd);
}

int net_bind(int fd, const void *addr, unsigned len) {
  struct sockaddr_in a;
  if (!net_is_socket(fd)) { errno = EBADF; return -1; }
  return from_bionic(addr, len, &a) ? -1 : nxnet_bind(fd, &a);
}

int net_connect(int fd, const void *addr, unsigned len) {
  struct sockaddr_in a;
  if (!net_is_socket(fd)) { errno = EBADF; return -1; }
  return from_bionic(addr, len, &a) ? -1 : nxnet_connect(fd, &a);
}

int net_getsockname(int fd, void *addr, unsigned *len) {
  struct sockaddr_in a;
  if (!net_is_socket(fd)) { errno = EBADF; return -1; }
  if (nxnet_getsockname(fd, &a)) return -1;
  to_bionic(&a, addr, len);
  return 0;
}

// ssize_t, not int: see the note above net_errsz in imports.c.
ssize_t net_sendto(int fd, const void *p, size_t n, int flags, const void *addr, unsigned len) {
  struct sockaddr_in a;
  if (!net_is_socket(fd)) { errno = EBADF; return -1; }
  if (addr && from_bionic(addr, len, &a)) return -1;
  return nxnet_sendto(fd, p, n, flags_from_bionic(flags), addr ? &a : NULL);
}
ssize_t net_send(int fd, const void *p, size_t n, int flags) { return net_sendto(fd, p, n, flags, NULL, 0); }

ssize_t net_recvfrom(int fd, void *p, size_t n, int flags, void *addr, unsigned *len) {
  struct sockaddr_in a;
  if (!net_is_socket(fd)) { errno = EBADF; return -1; }
  memset(&a, 0, sizeof(a));
  const ssize_t got = nxnet_recvfrom(fd, p, n, flags_from_bionic(flags), &a);
  if (got >= 0) to_bionic(&a, addr, len);
  return got;
}
ssize_t net_recv(int fd, void *p, size_t n, int flags) { return net_recvfrom(fd, p, n, flags, NULL, NULL); }

static int option_from_bionic(int name) {
  switch (name) {
    case 2:  return SO_REUSEADDR;
    case 4:  return SO_ERROR;
    case 6:  return SO_BROADCAST;
    case 7:  return SO_SNDBUF;
    case 8:  return SO_RCVBUF;
    default: return -1;
  }
}

int net_setsockopt(int fd, int level, int name, const void *v, unsigned n) {
  if (!net_is_socket(fd)) { errno = EBADF; return -1; }
  const int o = level == B_SOL_SOCKET ? option_from_bionic(name) : -1;
  if (o < 0) { errno = ENOPROTOOPT; return -1; }
  if (o == SO_SNDBUF || o == SO_RCVBUF) {
    // ENet asks for 256 KB. The service refuses more than it was started with and
    // keeps what the socket has, which is enough; the engine only needs a yes.
    if (nxnet_setsockopt(fd, SOL_SOCKET, o, v, n)) errno = 0;
    return 0;
  }
  return nxnet_setsockopt(fd, SOL_SOCKET, o, v, n);
}

int net_getsockopt(int fd, int level, int name, void *v, unsigned *n) {
  if (!net_is_socket(fd)) { errno = EBADF; return -1; }
  const int o = level == B_SOL_SOCKET ? option_from_bionic(name) : -1;
  if (o < 0) { errno = ENOPROTOOPT; return -1; }
  return nxnet_getsockopt(fd, SOL_SOCKET, o, v, n);
}

int net_fcntl(int fd, int cmd, long arg) {
  switch (cmd) {
    case 3:  // F_GETFL
      return B_O_RDWR | (atomic_load(&s_nonblocking[fd]) ? B_O_NONBLOCK : 0);
    case 4:  // F_SETFL
      atomic_store(&s_nonblocking[fd], (arg & B_O_NONBLOCK) != 0);
      return nxnet_blocking(fd, !(arg & B_O_NONBLOCK)) < 0 ? -1 : 0;
    default: // F_GETFD, F_SETFD: there is no exec to close it for
      return 0;
  }
}

int net_ioctl(int fd, unsigned request, void *arg) {
  switch (request) {
    case 0x541B: return nxnet_pending(fd, arg);               // FIONREAD
    case 0x5421: return nxnet_blocking(fd, !*(const int *)arg); // FIONBIO
    default: errno = ENOTTY; return -1;
  }
}

// Only sockets can be waited for here. Asked about anything else it says what it
// said before there were sockets: nothing yet.
int net_poll(void *fds, unsigned long n, int timeout) {
  struct pollfd *p = fds;   // the same layout and the same event bits in both
  for (unsigned long i = 0; i < n; i++)
    if (!net_is_socket(p[i].fd)) return 0;
  return n ? nxnet_poll(p, (unsigned)n, timeout) : 0;
}

// ---------------------------------------------------------------------------
// what LanPatches.cs wants to know
// ---------------------------------------------------------------------------

static uint32_t api_address(void) { uint32_t ip = 0, mask = 0; return nxnet_address(&ip, &mask) ? ip : 0; }
static uint32_t api_mask(void)    { uint32_t ip = 0, mask = 0; return nxnet_address(&ip, &mask) ? mask : 0; }
static int32_t  api_name(char *out, int32_t size) { return size > 0 && nxnet_player_name(out, (size_t)size); }
static void     api_session(int32_t on) { nxnet_stay_awake(on); }

// Handed over as an address in the environment. On Android the variable does not
// exist, and the same C# asks the system instead.
void net_publish_api(void) {
  static const struct {
    uint32_t (*address)(void);
    uint32_t (*mask)(void);
    int32_t (*name)(char *, int32_t);
    uint64_t (*device)(void);
    void (*session)(int32_t);
  } api = { api_address, api_mask, api_name, nxnet_device, api_session };
  char text[24];
  snprintf(text, sizeof(text), "%llu", (unsigned long long)(uintptr_t)&api);
  setenv("STS2_NET_API", text, 1);
}

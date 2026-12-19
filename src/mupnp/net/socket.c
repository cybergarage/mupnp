/******************************************************************
 *
 * mUPnP for C
 *
 * Copyright (C) Satoshi Konno 2005
 * Copyright (C) 2006 Nokia Corporation. All rights reserved.
 *
 * This is licensed under BSD-style license, see file COPYING.
 *
 ******************************************************************/

#include <mupnp/net/interface.h>
#include <mupnp/net/socket.h>
#include <mupnp/util/time.h>
#if defined(ESP_PLATFORM)
#include <esp_timer.h>
#include <mupnp/util/thread.h>
#include <sys/select.h>
#endif
/*
#include <mupnp/ssdp/ssdp.h>
*/

#include <mupnp/util/log.h>

#include "../ssdp/diagnostics_internal.h"

#if defined(MUPNP_USE_OPENSSL)
#include <openssl/err.h>
#endif

#include <limits.h>
#include <stdint.h>
#include <time.h>

#if !defined(WIN32) && !defined(BTRON) && !defined(ITRON) && !defined(TENGINE) && !defined(ESP_PLATFORM)
#define MUPNP_SOCKET_POSIX_COOPERATIVE
#include <mupnp/util/thread.h>
#include <poll.h>
#include <sys/select.h>
#endif
#include <string.h>

#if !defined(WINCE)
#include <errno.h>
#endif

#if (defined(WIN32) || defined(__CYGWIN__)) && !defined(ITRON)
#include <winsock2.h>
#include <ws2tcpip.h>
#if defined(MUPNP_USE_OPENSSL)
#pragma comment(lib, "libeay32MD.lib")
#pragma comment(lib, "ssleay32MD.lib")
#endif
#else
#if defined(BTRON) || (defined(TENGINE) && !defined(MUPNP_TENGINE_NET_KASAGO))
#include <btron/bsocket.h>
#include <net/sock_com.h>
#include <string.h> //for mem___()
#include <typedef.h>
#elif defined(ITRON)
#include <kernel.h>
#if defined(NORTiAPI)
#include <nonet.h>
#endif
#elif defined(TENGINE) && defined(MUPNP_TENGINE_NET_KASAGO)
#include <btron/kasago.h>
#include <string.h> //for mem___()
#include <sys/svc/ifkasago.h>
#include <tk/tkernel.h>
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#if !defined(ESP_PLATFORM)
#include <signal.h>
#endif
#include <sys/socket.h>
#include <sys/types.h>
#include <unistd.h>
#endif
#endif

/*
#define SOCKET_DEBUG
*/

#if defined(ESP_PLATFORM) || defined(MUPNP_SOCKET_POSIX_COOPERATIVE)
/* Keep cancellation in the C socket wrapper. A stopped worker observes its
 * runnable flag within 100ms without signals or cross-thread descriptor close.
 * A single monotonic deadline covers retries, including spurious readiness. */
static int64_t mupnp_socket_monotonic(void)
{
#if defined(ESP_PLATFORM)
  return esp_timer_get_time();
#else
  struct timespec now;
  if (clock_gettime(CLOCK_MONOTONIC, &now) != 0)
    return -1;
  return (int64_t)now.tv_sec * 1000000 + now.tv_nsec / 1000;
#endif
}

static bool mupnp_socket_worker_stopped(void)
{
  mUpnpThread* thread = mupnp_thread_self();
  return thread && !mupnp_thread_isrunnable(thread);
}

static int64_t mupnp_socket_deadline(mUpnpSocket* sock, bool writing)
{
  int64_t duration = (int64_t)sock->timeout * 1000000;
#if defined(MUPNP_SOCKET_POSIX_COOPERATIVE)
  /* Honor descriptor timeouts too, including caller-supplied subsecond values. */
  struct timeval timeout;
  socklen_t length = sizeof(timeout);
  if (getsockopt(sock->id, SOL_SOCKET, writing ? SO_SNDTIMEO : SO_RCVTIMEO, &timeout, &length) != 0)
    return -1;
  duration = (int64_t)timeout.tv_sec * 1000000 + timeout.tv_usec;
#else
  (void)writing;
#endif
  if (duration <= 0)
    return 0;
  int64_t now = mupnp_socket_monotonic();
  return now < 0 ? -1 : now + duration;
}

#if defined(MUPNP_SOCKET_POSIX_COOPERATIVE)
#define MUPNP_SOCKET_IO_FLAGS MSG_DONTWAIT
static bool mupnp_socket_nonblocking(mUpnpSocket* sock)
{
  int flags = fcntl(sock->id, F_GETFL, 0);
  return flags >= 0 && (flags & O_NONBLOCK);
}

/* Darwin may not honor MSG_DONTWAIT for every send path. A short native
 * timeout bounds the syscall too; restore the caller's option immediately.
 * Read and write options are independent, so a UDP sender does not change a
 * simultaneous receiver's descriptor flags or receive timeout. */
static ssize_t mupnp_socket_transfer(mUpnpSocket* sock, void* buffer, size_t length, bool writing, struct sockaddr* address, socklen_t* addressLength, mUpnpSsdpSendCounters* counters)
{
  struct timeval original;
  int option = writing ? SO_SNDTIMEO : SO_RCVTIMEO;
  bool bounded = false;
  if (writing && !mupnp_socket_nonblocking(sock)) {
    socklen_t size = sizeof(original);
    if (getsockopt(sock->id, SOL_SOCKET, option, &original, &size) != 0)
      return -1;
    if (original.tv_sec > 0 || original.tv_usec == 0 || original.tv_usec > 100000) {
      struct timeval slice = { 0, 100000 };
      if (setsockopt(sock->id, SOL_SOCKET, option, &slice, sizeof(slice)) != 0)
        return -1;
      bounded = true;
    }
  }
  ssize_t result;
  if (writing)
    result = address ? sendto(sock->id, buffer, length, MSG_DONTWAIT, address, *addressLength)
                     : send(sock->id, buffer, length, MSG_DONTWAIT);
  else
    result = address ? recvfrom(sock->id, buffer, length, MSG_DONTWAIT, address, addressLength)
                     : recv(sock->id, buffer, length, MSG_DONTWAIT);
  int error = errno;
  if (writing && address)
    mupnp_ssdp_diagnostic_send_result(counters, result, length);
  if (bounded && setsockopt(sock->id, SOL_SOCKET, option, &original, sizeof(original)) != 0)
    return -1;
  errno = error;
  return result;
}

static int mupnp_socket_restoreflags(mUpnpSocket* sock, int flags, int result)
{
  int error = errno;
  if (fcntl(sock->id, F_SETFL, flags) < 0)
    return -1;
  errno = error;
  return result;
}
#else
#define MUPNP_SOCKET_IO_FLAGS 0
#define mupnp_socket_nonblocking(sock) false
#endif

static bool mupnp_socket_waitready(mUpnpSocket* sock, bool writing, int64_t deadline)
{
  if (deadline < 0)
    return false;
  for (;;) {
#if defined(ESP_PLATFORM)
    fd_set fds;
#endif
    struct timeval interval = { 0, 100000 };
    if (mupnp_socket_worker_stopped()) {
      errno = EINTR;
      return false;
    }
    if (sock->id < 0
#if defined(ESP_PLATFORM)
        || sock->id >= FD_SETSIZE
#endif
    ) {
      errno = EBADF;
      return false;
    }
    if (deadline) {
      int64_t now = mupnp_socket_monotonic();
      if (now < 0)
        return false;
      int64_t remaining = deadline - now;
      if (remaining <= 0) {
#if defined(ESP_PLATFORM)
        errno = ETIMEDOUT;
#else
        /* Preserve the native SO_RCVTIMEO/SO_SNDTIMEO error contract. */
        errno = EAGAIN;
#endif
        return false;
      }
      if (remaining < interval.tv_usec)
        interval.tv_usec = remaining;
    }
#if defined(MUPNP_SOCKET_POSIX_COOPERATIVE)
    struct pollfd descriptor = { sock->id, writing ? POLLOUT : POLLIN, 0 };
    int result = poll(&descriptor, 1, (int)((interval.tv_usec + 999) / 1000));
    if (result > 0 && (descriptor.revents & POLLNVAL)) {
      errno = EBADF;
      return false;
    }
#else
    FD_ZERO(&fds);
    FD_SET(sock->id, &fds);
    int result = select(sock->id + 1, writing ? NULL : &fds, writing ? &fds : NULL, NULL, &interval);
#endif
    if (result > 0)
      return true;
    if (result < 0 && errno != EINTR)
      return false;
  }
}
#endif

#if defined(MUPNP_USE_OPENSSL) && defined(MUPNP_SOCKET_POSIX_COOPERATIVE)
/* SSL may have buffered plaintext, or require the opposite I/O direction.
 * Attempt first, then wait for the direction reported by SSL_get_error.
 * Never change certificate validation or turn a TLS error into plaintext I/O. */
static int mupnp_socket_ssl_perform(mUpnpSocket* sock, void* buffer, int length, int operation)
{
  int flags = fcntl(sock->id, F_GETFL, 0);
  if (flags < 0)
    return -1;
  int64_t deadline = mupnp_socket_deadline(sock, operation == 2);
  if (deadline < 0)
    return -1;
  if (fcntl(sock->id, F_SETFL, flags | O_NONBLOCK) < 0)
    return -1;
  int result = -1;
  for (;;) {
    if (mupnp_socket_worker_stopped()) {
      errno = EINTR;
      break;
    }
    ERR_clear_error();
    errno = 0;
    result = operation == 0 ? SSL_connect(sock->ssl)
        : operation == 1    ? SSL_read(sock->ssl, buffer, length)
                            : SSL_write(sock->ssl, buffer, length);
    if (result > 0 || (flags & O_NONBLOCK))
      break;
    int error = SSL_get_error(sock->ssl, result);
    if (error != SSL_ERROR_WANT_READ && error != SSL_ERROR_WANT_WRITE)
      break;
    if (!mupnp_socket_waitready(sock, error == SSL_ERROR_WANT_WRITE, deadline)) {
      result = -1;
      break;
    }
  }
  return mupnp_socket_restoreflags(sock, flags, result);
}
#endif

/****************************************
 * static variable
 ****************************************/

#if !defined(ESP_PLATFORM)
static int socketCnt = 0;
#endif

#if defined(MUPNP_NET_USE_SOCKET_LIST)
static mUpnpSocketList* socketList;
#endif

#if defined(TENGINE) && defined(MUPNP_TENGINE_NET_KASAGO)
ttUserInterface kaInterfaceHandle;
#endif

/****************************************
 * prototype
 ****************************************/

#if !defined(ITRON)
bool mupnp_socket_tosockaddrin(const char* addr, int port, struct sockaddr_in* sockaddr, bool isBindAddr);
#endif

#if !defined(BTRON) && !defined(ITRON) && !defined(TENGINE)
bool mupnp_socket_tosockaddrinfo(int sockType, const char* addr, int port, struct addrinfo** addrInfo, bool isBindAddr);
#endif

#define mupnp_socket_getrawtype(socket) (((socket->type & MUPNP_NET_SOCKET_STREAM) == MUPNP_NET_SOCKET_STREAM) ? SOCK_STREAM : SOCK_DGRAM)

#if defined(TENGINE) && defined(MUPNP_TENGINE_NET_KASAGO)
#define mupnp_socket_getprototype(socket) ((socket->type == MUPNP_NET_SOCKET_STREAM) ? IPPROTO_TCP : IPPROTO_UDP)
#endif

#if defined(TENGINE) && defined(MUPNP_TENGINE_NET_KASAGO)
bool mupnp_socket_setmulticastinterface(mUpnpSocket* sock, char* ifaddr);
#endif

#if defined(MUPNP_NET_USE_SOCKET_LIST)
static int mupnp_socket_getavailableid(int type);
static int mupnp_socket_getavailableport();
#endif

#if defined(ITRON)
bool mupnp_socket_initwindowbuffer(mUpnpSocket* sock);
bool mupnp_socket_freewindowbuffer(mUpnpSocket* sock);
static ER mupnp_socket_udp_callback(ID cepid, FN fncd, VP parblk);
static ER mupnp_socket_tcp_callback(ID cepid, FN fncd, VP parblk);
static bool mupnp_socket_getavailablelocaladdress(T_IPV4EP* localAddr);
#endif

/****************************************
 *
 * Socket
 *
 ****************************************/

/****************************************
 * mupnp_socket_startup
 ****************************************/

void mupnp_socket_startup(void)
{
#if !defined(ESP_PLATFORM)
  mupnp_log_debug_l4("Entering...\n");

  if (socketCnt == 0) {
#if (defined(WIN32) || defined(__CYGWIN__)) && !defined(ITRON)
    WSADATA wsaData;
    int err;

#if defined DEBUG_MEM
    memdiags_probe("STARTING WINSOCK");
#endif

    err = WSAStartup(MAKEWORD(2, 2), &wsaData);

#if defined(WINCE)
    // Theo Beisch unfriendly exit, at least for WINCE
    if (err) {
// startup error
#if defined DEBUG
      printf("######## WINSOCK startup error %d\n", err);
#endif // DEBUG
    }

#if defined DEBUG_MEM
    memdiags_probe("WINSOCK STARTED");
#endif

#endif // WINCE
#elif defined(ITRON) && defined(NORTiAPI)
    tcp_ini();
#elif defined(TENGINE) && defined(MUPNP_TENGINE_NET_KASAGO)
    kaInterfaceHandle = ka_tfAddInterface(MUPNP_NET_DEFAULT_IFNAME);
#endif

#if (!defined(WIN32) || defined(__CYGWIN__)) && !defined(BTRON) && !defined(ITRON) && !defined(TENGINE) && !defined(ESP_PLATFORM)
    // Thanks for Brent Hills (10/26/04)
    signal(SIGPIPE, SIG_IGN);
#endif

#if defined(MUPNP_NET_USE_SOCKET_LIST)
    socketList = mupnp_socketlist_new();
#endif

#if defined(MUPNP_USE_OPENSSL)
    SSL_library_init();
#endif
  }
  socketCnt++;

  mupnp_log_debug_l4("Leaving...\n");
#endif
}

/****************************************
 * mupnp_socket_cleanup
 ****************************************/

void mupnp_socket_cleanup(void)
{
#if !defined(ESP_PLATFORM)
  mupnp_log_debug_l4("Entering...\n");

  socketCnt--;
  if (socketCnt <= 0) {
#if (defined(WIN32) || defined(__CYGWIN__)) && !defined(ITRON)
    WSACleanup();
#endif

#if (!defined(WIN32) || defined(__CYGWIN__)) && !defined(BTRON) && !defined(ITRON) && !defined(TENGINE) && !defined(ESP_PLATFORM)
    // Thanks for Brent Hills (10/26/04)
    signal(SIGPIPE, SIG_DFL);
#endif

#if defined(MUPNP_NET_USE_SOCKET_LIST)
    mupnp_socketlist_delete(socketList);
#endif
  }

  mupnp_log_debug_l4("Leaving...\n");
#endif
}

/****************************************
 * mupnp_socket_applytimeout
 ****************************************/

/* Applies sock->timeout as the receive/send timeout of the descriptor. */
static bool mupnp_socket_applytimeout(const mUpnpSocket* sock)
{
  if (!sock)
    return false;
#if defined(ESP_PLATFORM)
  /* ESP-IDF descriptors are nonblocking; sock->timeout is honoured while
     polling in mupnp_socket_waitready(). */
  return true;
#elif defined(BTRON) || defined(TENGINE) || defined(ITRON)
  return false;
#elif defined(WIN32) && !defined(__CYGWIN__)
  /* Winsock takes the timeout as a DWORD in milliseconds, not a timeval. */
  DWORD timeout = (DWORD)sock->timeout * 1000;
  if (setsockopt(sock->id, SOL_SOCKET, SO_RCVTIMEO, (const char*)&timeout, sizeof(timeout)) != 0)
    return false;
  return (setsockopt(sock->id, SOL_SOCKET, SO_SNDTIMEO, (const char*)&timeout, sizeof(timeout)) == 0) ? true : false;
#else
  struct timeval timeout;
  timeout.tv_sec = (time_t)sock->timeout;
  timeout.tv_usec = 0;
  if (setsockopt(sock->id, SOL_SOCKET, SO_RCVTIMEO, (const char*)&timeout, sizeof(timeout)) != 0)
    return false;
  return (setsockopt(sock->id, SOL_SOCKET, SO_SNDTIMEO, (const char*)&timeout, sizeof(timeout)) == 0) ? true : false;
#endif
}

#if !defined(ESP_PLATFORM) && !defined(BTRON) && !defined(TENGINE) && !defined(ITRON)

/****************************************
 * mupnp_socket_connectwithtimeout
 ****************************************/

/* connect() honouring sock->timeout (issue #10). A blocking connect() to an
   unreachable or silently dropped peer only fails after the kernel's own
   timeout (minutes on most systems), which stalled the control point while
   fetching device descriptions. When a timeout is set, the descriptor is
   switched to nonblocking mode, the connection is awaited for at most
   sock->timeout seconds, and blocking mode is restored. Returns 0 on success
   and -1 on failure, like connect(). */
static int mupnp_socket_connectwithtimeout(mUpnpSocket* sock, const struct sockaddr* addr, socklen_t addrLen)
{
#if defined(MUPNP_SOCKET_POSIX_COOPERATIVE)
  if (mupnp_socket_worker_stopped()) {
    errno = EINTR;
    return -1;
  }
  int flags = fcntl(sock->id, F_GETFL, 0);
  if (flags < 0)
    return -1;
  if ((flags & O_NONBLOCK) && sock->timeout <= 0)
    return connect(sock->id, addr, addrLen);
  int64_t deadline = mupnp_socket_deadline(sock, true);
  if (deadline < 0 || fcntl(sock->id, F_SETFL, flags | O_NONBLOCK) < 0)
    return -1;
  int result = connect(sock->id, addr, addrLen);
  if (result != 0 && (errno == EINPROGRESS || errno == EALREADY)) {
    if (!mupnp_socket_waitready(sock, true, deadline)) {
      if (errno == EAGAIN)
        errno = ETIMEDOUT;
      result = -1;
    }
    else {
      int error = 0;
      socklen_t errorLen = sizeof(error);
      result = getsockopt(sock->id, SOL_SOCKET, SO_ERROR, &error, &errorLen);
      if (result == 0 && error) {
        errno = error;
        result = -1;
      }
    }
  }
  return mupnp_socket_restoreflags(sock, flags, result);
#else

  fd_set writeFds;
  fd_set errorFds;
  struct timeval timeout = { 0, 0 };
  int error = 0;
  socklen_t errorLen = sizeof(error);
  int ret = -1;
#if defined(WIN32) && !defined(__CYGWIN__)
  u_long mode = 0;
#else
  int flags = 0;
#endif

  if (sock->timeout <= 0 || mupnp_socket_isbound(sock) == false)
    return connect(sock->id, addr, addrLen);

#if defined(WIN32) && !defined(__CYGWIN__)
  mode = 1;
  if (ioctlsocket(sock->id, FIONBIO, &mode) != 0)
    return connect(sock->id, addr, addrLen);
  ret = connect(sock->id, addr, addrLen);
  if (ret != 0 && WSAGetLastError() != WSAEWOULDBLOCK) {
    mode = 0;
    ioctlsocket(sock->id, FIONBIO, &mode);
    return -1;
  }
#else
  if (FD_SETSIZE <= sock->id)
    return connect(sock->id, addr, addrLen);
  flags = fcntl(sock->id, F_GETFL, 0);
  if (flags < 0 || fcntl(sock->id, F_SETFL, flags | O_NONBLOCK) < 0)
    return connect(sock->id, addr, addrLen);
  ret = connect(sock->id, addr, addrLen);
  if (ret != 0 && errno != EINPROGRESS) {
    error = errno;
    fcntl(sock->id, F_SETFL, flags);
    errno = error;
    return -1;
  }
#endif

  if (ret != 0) {
    FD_ZERO(&writeFds);
    FD_SET(sock->id, &writeFds);
    FD_ZERO(&errorFds);
    FD_SET(sock->id, &errorFds);
    timeout.tv_sec = sock->timeout;
    timeout.tv_usec = 0;
    ret = select((int)sock->id + 1, NULL, &writeFds, &errorFds, &timeout);
#if !defined(WIN32) || defined(__CYGWIN__)
    /* Linux updates the timeout to the time remaining, so retrying after a
       signal keeps the overall limit. */
    while (ret < 0 && errno == EINTR) {
      FD_ZERO(&writeFds);
      FD_SET(sock->id, &writeFds);
      FD_ZERO(&errorFds);
      FD_SET(sock->id, &errorFds);
      ret = select((int)sock->id + 1, NULL, &writeFds, &errorFds, &timeout);
    }
#endif
    if (ret == 0) {
      error = ETIMEDOUT;
      ret = -1;
    }
    else if (0 < ret) {
      if (getsockopt(sock->id, SOL_SOCKET, SO_ERROR, (char*)&error, &errorLen) != 0)
        error = errno;
      ret = (error == 0) ? 0 : -1;
    }
  }

#if defined(WIN32) && !defined(__CYGWIN__)
  mode = 0;
  ioctlsocket(sock->id, FIONBIO, &mode);
#else
  fcntl(sock->id, F_SETFL, flags);
  if (ret != 0 && error != 0)
    errno = error;
#endif

  return ret;
#endif
}

#endif

/****************************************
 * mupnp_socket_new
 ****************************************/

mUpnpSocket* mupnp_socket_new(int type)
{
  mUpnpSocket* sock;

  mupnp_log_debug_l4("Entering...\n");

  mupnp_socket_startup();

  sock = (mUpnpSocket*)malloc(sizeof(mUpnpSocket));

  if (NULL != sock) {
#if defined(WIN32) && !defined(__CYGWIN__) && !defined(__MINGW32__) && !defined(ITRON)
    sock->id = INVALID_SOCKET;
#else
    sock->id = -1;
#endif

    mupnp_socket_settype(sock, type);
    sock->timeout = 0;
    mupnp_socket_setdirection(sock, MUPNP_NET_SOCKET_NONE);

    sock->ipaddr = mupnp_string_new();

    mupnp_socket_setaddress(sock, "");
    mupnp_socket_setport(sock, -1);

#if defined(ITRON)
    sock->sendWinBuf = NULL;
    sock->recvWinBuf = NULL;
#endif

#if defined(MUPNP_USE_OPENSSL)
    sock->ctx = NULL;
    sock->ssl = NULL;
#endif
  }

  mupnp_log_debug_l4("Leaving...\n");

  return sock;
}

/****************************************
 * mupnp_socket_delete
 ****************************************/

bool mupnp_socket_delete(mUpnpSocket* sock)
{
  mupnp_log_debug_l4("Entering...\n");

  mupnp_socket_close(sock);
  mupnp_string_delete(sock->ipaddr);
#if defined(ITRON)
  mupnp_socket_freewindowbuffer(sock);
#endif
  free(sock);
  mupnp_socket_cleanup();

  mupnp_log_debug_l4("Leaving...\n");

  return true;
}

/****************************************
 * mupnp_socket_isbound
 ****************************************/

bool mupnp_socket_isbound(mUpnpSocket* sock)
{
  mupnp_log_debug_l4("Entering...\n");

  mupnp_log_debug_l4("Leaving...\n");

#if defined(WIN32) && !defined(__CYGWIN__) && !defined(__MINGW32__) && !defined(ITRON)
  return (sock->id != INVALID_SOCKET) ? true : false;
#else
#if defined(ESP_PLATFORM)
  return sock->id >= 0;
#else
  return (0 < sock->id) ? true : false;
#endif
#endif
}

/****************************************
 * mupnp_socket_setid
 ****************************************/

void mupnp_socket_setid(mUpnpSocket* socket, SOCKET value)
{
#if defined(WIN32) || defined(HAVE_IP_PKTINFO) || (!defined(WIN32) || defined(__CYGWIN__)) && !defined(BTRON) && !defined(ITRON) && !defined(TENGINE) && defined(HAVE_SO_NOSIGPIPE)
  int on = 1;
#endif

  mupnp_log_debug_l4("Entering...\n");

  socket->id = value;
#if defined(ESP_PLATFORM)
  if (value >= 0) {
    int flags = fcntl(value, F_GETFL, 0);
    if (flags < 0 || fcntl(value, F_SETFL, flags | O_NONBLOCK) < 0) {
      int error = errno;
      close(value);
      socket->id = -1;
      errno = error;
    }
  }
#endif

#if defined(WIN32) || defined(HAVE_IP_PKTINFO)
  if (MUPNP_NET_SOCKET_DGRAM == mupnp_socket_gettype(socket))
    setsockopt(socket->id, IPPROTO_IP, IP_PKTINFO, (const char*)&on, sizeof(on));
#endif

#if (!defined(WIN32) || defined(__CYGWIN__)) && !defined(BTRON) && !defined(ITRON) && !defined(TENGINE) && defined(HAVE_SO_NOSIGPIPE)
  setsockopt(socket->id, SOL_SOCKET, SO_NOSIGPIPE, &on, sizeof(on));
#endif

  /* A timeout requested before the descriptor existed (for example by
     mupnp_http_request_post() before connect) is applied now. */
  if (0 < socket->timeout && mupnp_socket_isbound(socket) == true)
    mupnp_socket_applytimeout(socket);

  mupnp_log_debug_l4("Leaving...\n");
}

/****************************************
 * mupnp_socket_close
 ****************************************/

bool mupnp_socket_close(mUpnpSocket* sock)
{
  mupnp_log_debug_l4("Entering...\n");

  if (mupnp_socket_isbound(sock) == false)
    return true;

#if defined(MUPNP_USE_OPENSSL)
  if (mupnp_socket_isssl(sock) == true) {
    if (sock->ssl) {
      SSL_shutdown(sock->ssl);
      SSL_free(sock->ssl);
      sock->ssl = NULL;
    }
    if (sock->ctx) {
      SSL_CTX_free(sock->ctx);
      sock->ctx = NULL;
    }
  }
#endif

#if (defined(WIN32) || defined(__CYGWIN__)) && !defined(ITRON)
#if !defined(WINCE)
  WSAAsyncSelect(sock->id, NULL, 0, FD_CLOSE);
#endif
  shutdown(sock->id, SD_BOTH);
#if defined WINCE
  {
    int nRet = 1;
    char achDiscard[256];
    while (nRet && (nRet != SOCKET_ERROR)) {
      if (nRet > 0) {
        achDiscard[nRet] = (char)0;
#if defined DEBUG_SOCKET
        printf("DUMMY READ WHILE CLOSING SOCKET \n%s\n", achDiscard);
#endif
      }
      nRet = recv(sock->id, achDiscard, 128, 0);
    }
  }
#endif
  closesocket(sock->id);
#if !defined(__CYGWIN__) && !defined(__MINGW32__)
  sock->id = INVALID_SOCKET;
#else
  sock->id = -1;
#endif
#else
#if defined(BTRON) || (defined(TENGINE) && !defined(MUPNP_TENGINE_NET_KASAGO))
  so_shutdown(sock->id, 2);
  so_close(sock->id);
#elif defined(TENGINE) && defined(MUPNP_TENGINE_NET_KASAGO)
  ka_tfClose(sock->id);
#elif defined(ITRON)
  if (mupnp_socket_issocketstream(sock) == true) {
    tcp_can_cep(sock->id, TFN_TCP_ALL);
    tcp_sht_cep(sock->id);
    tcp_del_cep(sock->id);
    tcp_cls_cep(sock->id, TMO_FEVR);
    tcp_del_rep(sock->id);
  }
  else {
    udp_can_cep(sock->id, TFN_UDP_ALL);
    udp_del_cep(sock->id);
  }
#else
  int flag = fcntl(sock->id, F_GETFL, 0);
  if (0 <= flag)
    fcntl(sock->id, F_SETFL, flag | O_NONBLOCK);
  shutdown(sock->id, 2);
  close(sock->id);
#endif
  sock->id = -1;
#endif

  mupnp_socket_setaddress(sock, "");
  mupnp_socket_setport(sock, -1);

  return true;

  mupnp_log_debug_l4("Leaving...\n");
}

/****************************************
 * mupnp_socket_listen
 ****************************************/

bool mupnp_socket_listen(mUpnpSocket* sock)
{
#if defined(BTRON) || (defined(TENGINE) && !defined(MUPNP_TENGINE_NET_KASAGO))
  ERR ret = so_listen(sock->id, 10);
#elif defined(TENGINE) && defined(MUPNP_TENGINE_NET_KASAGO)
  ERR ret = ka_listen(sock->id, 10);
#elif defined(ITRON)
  /**** Not Supported ****/
  int ret = 0;
#else
  int ret = listen(sock->id, SOMAXCONN);
#endif

  mupnp_log_debug_l4("Entering...\n");

  return (ret == 0) ? true : false;

  mupnp_log_debug_l4("Leaving...\n");
}

/****************************************
 * mupnp_socket_bind
 ****************************************/

bool mupnp_socket_bind(mUpnpSocket* sock, int bindPort, const char* bindAddr, bool bindFlag, bool reuseFlag)
{
#if defined(BTRON) || defined(TENGINE)
  struct sockaddr_in sockaddr;
  ERR ret;
#elif defined(ITRON)
  T_UDP_CCEP udpccep = { 0, { IPV4_ADDRANY, UDP_PORTANY }, (FP)mupnp_socket_udp_callback };
  T_TCP_CREP tcpcrep = { 0, { IPV4_ADDRANY, 0 } };
  T_TCP_CCEP tcpccep = { 0, sock->sendWinBuf, MUPNP_NET_SOCKET_WINDOW_BUFSIZE, sock->recvWinBuf, MUPNP_NET_SOCKET_WINDOW_BUFSIZE, (FP)mupnp_socket_tcp_callback };
#else
  struct addrinfo* addrInfo;
  int ret;
#endif

  mupnp_log_debug_l4("Entering...\n");

#if defined(ESP_PLATFORM)
  if (bindPort < 0)
#else
  if (bindPort <= 0 /* || bindAddr == NULL*/)
#endif
    return false;

#if defined(BTRON) || (defined(TENGINE) && !defined(MUPNP_TENGINE_NET_KASAGO))
  if (mupnp_socket_tosockaddrin(bindAddr, bindPort, &sockaddr, bindFlag) == false)
    return false;
  mupnp_socket_setid(sock, so_socket(PF_INET, mupnp_socket_getrawtype(sock), 0));
  if (sock->id < 0)
    return false;
  if (reuseFlag == true) {
    if (mupnp_socket_setreuseaddress(sock, true) == false) {
      mupnp_socket_close(sock);
      return false;
    }
  }
  ret = so_bind(sock->id, (SOCKADDR*)&sockaddr, sizeof(struct sockaddr_in));
  if (ret < 0) {
    mupnp_socket_close(sock);
    return false;
  }
#elif defined(TENGINE) && defined(MUPNP_TENGINE_NET_KASAGO)
  if (mupnp_socket_tosockaddrin(bindAddr, bindPort, &sockaddr, bindFlag) == false)
    return false;
  mupnp_socket_setid(sock, ka_socket(PF_INET, mupnp_socket_getrawtype(sock), mupnp_socket_getprototype(sock)));
  if (sock->id < 0)
    return false;
  /*
        if (mupnp_socket_setmulticastinterface(sock, bindAddr) == false)
                return false;
        */
  if (reuseFlag == true) {
    if (mupnp_socket_setreuseaddress(sock, true) == false) {
      mupnp_socket_close(sock);
      return false;
    }
  }
  ret = ka_bind(sock->id, (struct sockaddr*)&sockaddr, sizeof(struct sockaddr_in));
  if (ret < 0) {
    mupnp_socket_close(sock);
    return false;
  }
#elif defined(ITRON)
  mupnp_socket_setid(sock, mupnp_socket_getavailableid(mupnp_socket_issocketstream(sock)));
  if (sock->id < 0)
    return false;
  if (mupnp_socket_issocketstream(sock) == true) {
    if (bindAddr != NULL)
      tcpcrep.myaddr.ipaddr = ascii_to_ipaddr(bindAddr);
    tcpcrep.myaddr.ipaddr = htons(bindPort);
    if (tcp_cre_rep(sock->id, &tcpcrep) != E_OK) {
      mupnp_socket_close(sock);
      return false;
    }
    if (tcp_cre_cep(sock->id, &tcpccep) != E_OK) {
      mupnp_socket_close(sock);
      return false;
    }
  }
  else {
    if (bindAddr != NULL)
      udpccep.myaddr.ipaddr = ascii_to_ipaddr(bindAddr);
    udpccep.myaddr.ipaddr = htons(bindPort);
    if (udp_cre_cep(sock->id, &udpccep) != E_OK) {
      mupnp_socket_close(sock);
      return false;
    }
  }
#else
  if (mupnp_socket_tosockaddrinfo(mupnp_socket_getrawtype(sock), bindAddr, bindPort, &addrInfo, bindFlag) == false)
    return false;
  mupnp_socket_setid(sock, socket(addrInfo->ai_family, addrInfo->ai_socktype, 0));
  if (sock->id == -1) {
    freeaddrinfo(addrInfo);
    return false;
  }
  if (reuseFlag == true) {
    if (mupnp_socket_setreuseaddress(sock, true) == false) {
      freeaddrinfo(addrInfo);
      mupnp_socket_close(sock);
      return false;
    }
  }
#if defined(ESP_PLATFORM)
  if (mupnp_socket_isdatagramstream(sock) && bindAddr) {
    struct in_addr interfaceAddress;
    if (inet_pton(AF_INET, bindAddr, &interfaceAddress) != 1 || setsockopt(sock->id, IPPROTO_IP, IP_MULTICAST_IF, &interfaceAddress, sizeof(interfaceAddress)) != 0) {
      freeaddrinfo(addrInfo);
      mupnp_socket_close(sock);
      return false;
    }
  }
#endif
  ret = bind(sock->id, addrInfo->ai_addr, addrInfo->ai_addrlen);
  freeaddrinfo(addrInfo);
#endif

#if !defined(ITRON)
  if (ret != 0) {
    mupnp_socket_close(sock);
    return false;
  }
#endif

  mupnp_socket_setdirection(sock, MUPNP_NET_SOCKET_SERVER);
  mupnp_socket_setaddress(sock, bindAddr);
  mupnp_socket_setport(sock, bindPort);

  mupnp_log_debug_l4("Leaving...\n");

  return true;
}

/****************************************
 * mupnp_socket_accept
 ****************************************/

bool mupnp_socket_accept(mUpnpSocket* serverSock, mUpnpSocket* clientSock)
{
  struct sockaddr_in sockaddr;
  socklen_t socklen;
  char localAddr[MUPNP_NET_SOCKET_MAXHOST];
#if !defined(ESP_PLATFORM)
  char localPort[MUPNP_NET_SOCKET_MAXSERV];
#endif
#if defined(BTRON) || (defined(TENGINE) && !defined(MUPNP_TENGINE_NET_KASAGO))
  struct sockaddr_in sockaddr;
  W nLength = sizeof(struct sockaddr_in);
  mupnp_socket_setid(clientSock, so_accept(serverSock->id, (SOCKADDR*)&sockaddr, &nLength));
#elif defined(TENGINE) && defined(MUPNP_TENGINE_NET_KASAGO)
  struct sockaddr_in sockaddr;
  int nLength = sizeof(struct sockaddr_in);
  mupnp_socket_setid(clientSock, ka_accept(serverSock->id, (struct sockaddr*)&sockaddr, &nLength));
#elif defined(ITRON)
  T_IPV4EP dstAddr;
  if (tcp_acp_cep(serverSock->id, serverSock->id, &dstAddr, TMO_FEVR) != E_OK)
    return false;
  mupnp_socket_setid(clientSock, mupnp_socket_getid(serverSock));
#else
  struct sockaddr_storage sockClientAddr;
  socklen_t nLength = sizeof(sockClientAddr);
#if defined(ESP_PLATFORM) || defined(MUPNP_SOCKET_POSIX_COOPERATIVE)
  int64_t deadline = mupnp_socket_deadline(serverSock, false);
  int accepted = -1;
  bool nonblocking = mupnp_socket_nonblocking(serverSock);
#if defined(MUPNP_SOCKET_POSIX_COOPERATIVE)
  int flags = fcntl(serverSock->id, F_GETFL, 0);
  if (flags < 0 || fcntl(serverSock->id, F_SETFL, flags | O_NONBLOCK) < 0)
    return false;
#endif
  do {
    if (!nonblocking && !mupnp_socket_waitready(serverSock, false, deadline))
      break;
    nLength = sizeof(sockClientAddr);
    accepted = accept(serverSock->id, (struct sockaddr*)&sockClientAddr, &nLength);
  } while (!nonblocking && accepted < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR || errno == ECONNABORTED));
#if defined(MUPNP_SOCKET_POSIX_COOPERATIVE)
  if (mupnp_socket_restoreflags(serverSock, flags, 0) < 0) {
    if (accepted >= 0)
      close(accepted);
    return false;
  }
  /* BSD may inherit the temporary listener mode; Linux does not. Preserve
   * the original blocking-listener contract on both platforms. */
  if (accepted >= 0 && !(flags & O_NONBLOCK)) {
    int clientFlags = fcntl(accepted, F_GETFL, 0);
    if (clientFlags < 0 || fcntl(accepted, F_SETFL, clientFlags & ~O_NONBLOCK) < 0) {
      int error = errno;
      close(accepted);
      errno = error;
      return false;
    }
  }
#endif
  mupnp_socket_setid(clientSock, accepted);
#else
  mupnp_socket_setid(clientSock, accept(serverSock->id, (struct sockaddr*)&sockClientAddr, &nLength));
#endif
#endif

  mupnp_log_debug_l4("Entering...\n");

#ifdef SOCKET_DEBUG
  mupnp_log_debug_s("clientSock->id = %d\n", clientSock->id);
#endif

#if defined(WIN32) && !defined(ITRON)
  if (clientSock->id == INVALID_SOCKET)
    return false;
#else
  if (clientSock->id < 0)
    return false;
#endif

  mupnp_socket_setaddress(clientSock, mupnp_socket_getaddress(serverSock));
  mupnp_socket_setport(clientSock, mupnp_socket_getport(serverSock));
  socklen = sizeof(struct sockaddr_in);

#if defined(ESP_PLATFORM)
  if (getsockname(clientSock->id, (struct sockaddr*)&sockaddr, &socklen) == 0 && inet_ntop(AF_INET, &sockaddr.sin_addr, localAddr, sizeof(localAddr))) {
#else
  if (getsockname(clientSock->id, (struct sockaddr*)&sockaddr, &socklen) == 0 && getnameinfo((struct sockaddr*)&sockaddr, socklen, localAddr, sizeof(localAddr), localPort, sizeof(localPort), NI_NUMERICHOST | NI_NUMERICSERV) == 0) {
#endif
    /* Set address for the sockaddr to real addr */
    mupnp_socket_setaddress(clientSock, localAddr);
  }

#ifdef SOCKET_DEBUG
  mupnp_log_debug_s("clientSock->id = %s\n", mupnp_socket_getaddress(clientSock));
  mupnp_log_debug_s("clientSock->id = %d\n", mupnp_socket_getport(clientSock));
#endif

  return true;

  mupnp_log_debug_l4("Leaving...\n");
}

/****************************************
 * mupnp_socket_connect
 ****************************************/

bool mupnp_socket_connect(mUpnpSocket* sock, const char* addr, int port)
{
#if defined(BTRON) || (defined(TENGINE) && !defined(MUPNP_TENGINE_NET_KASAGO))
  ERR ret;
  struct sockaddr_in sockaddr;
  if (mupnp_socket_tosockaddrin(addr, port, &sockaddr, true) == false)
    return false;
  if (mupnp_socket_isbound(sock) == false)
    mupnp_socket_setid(sock, so_socket(PF_INET, mupnp_socket_getrawtype(sock), 0));
  ret = so_connect(sock->id, (SOCKADDR*)&sockaddr, sizeof(struct sockaddr_in));
#elif defined(TENGINE) && defined(MUPNP_TENGINE_NET_KASAGO)
  ERR ret;
  struct sockaddr_in sockaddr;
  if (mupnp_socket_tosockaddrin(addr, port, &sockaddr, true) == false)
    return false;
  if (mupnp_socket_isbound(sock) == false)
    mupnp_socket_setid(sock, ka_socket(PF_INET, mupnp_socket_getrawtype(sock), mupnp_socket_getprototype(sock)));
  ret = ka_connect(sock->id, (struct sockaddr*)&sockaddr, sizeof(struct sockaddr_in));
#elif defined(ITRON)
  T_TCP_CCEP tcpccep = { 0, sock->sendWinBuf, MUPNP_NET_SOCKET_WINDOW_BUFSIZE, sock->recvWinBuf, MUPNP_NET_SOCKET_WINDOW_BUFSIZE, (FP)mupnp_socket_tcp_callback };
  T_IPV4EP localAddr;
  T_IPV4EP dstAddr;
  ER ret;
  if (mupnp_socket_getavailablelocaladdress(&localAddr) == false)
    return false;
  if (mupnp_socket_isbound(sock) == false) {
    mupnp_socket_initwindowbuffer(sock);
    mupnp_socket_setid(sock, mupnp_socket_getavailableid(mupnp_socket_issocketstream(sock)));
    if (tcp_cre_cep(sock->id, &tcpccep) != E_OK)
      return false;
  }
  dstAddr.ipaddr = ascii_to_ipaddr(addr);
  dstAddr.portno = htons(port);
  ret = tcp_con_cep(sock->id, &localAddr, &dstAddr, TMO_FEVR);
  if (ret == E_OK) {
    mupnp_socket_setaddress(sock, "" /*ipaddr_to_ascii(localAddr.ipaddr)*/);
    mupnp_socket_setport(sock, ntohs(localAddr.portno));
    ret = 0;
  }
  else
    ret = -1;
#else
  struct addrinfo* toaddrInfo;
  int ret;
  if (mupnp_socket_tosockaddrinfo(mupnp_socket_getrawtype(sock), addr, port, &toaddrInfo, true) == false)
    return false;
  if (mupnp_socket_isbound(sock) == false)
    mupnp_socket_setid(sock, socket(toaddrInfo->ai_family, toaddrInfo->ai_socktype, 0));
#if !defined(ESP_PLATFORM)
  ret = mupnp_socket_connectwithtimeout(sock, toaddrInfo->ai_addr, (socklen_t)toaddrInfo->ai_addrlen);
#else
  ret = connect(sock->id, toaddrInfo->ai_addr, toaddrInfo->ai_addrlen);
#endif
#if defined(ESP_PLATFORM)
  if (ret < 0 && errno == EINPROGRESS && mupnp_socket_waitready(sock, true, mupnp_socket_deadline(sock, false))) {
    int error = 0;
    socklen_t errorLen = sizeof(error);
    ret = getsockopt(sock->id, SOL_SOCKET, SO_ERROR, &error, &errorLen);
    if (ret == 0 && error) {
      errno = error;
      ret = -1;
    }
  }
#endif
  freeaddrinfo(toaddrInfo);
#endif

  mupnp_log_debug_l4("Entering...\n");

  mupnp_socket_setdirection(sock, MUPNP_NET_SOCKET_CLIENT);

#if defined(MUPNP_USE_OPENSSL)
  if (mupnp_socket_isssl(sock) == true) {
    if (ret != 0)
      return false;
#if OPENSSL_VERSION_NUMBER < 0x10002000L
    /* Older backends cannot enforce peer identity; fail closed. */
    mupnp_socket_close(sock);
    return false;
#else
    sock->ctx = SSL_CTX_new(SSLv23_client_method());
    if (!sock->ctx || SSL_CTX_set_default_verify_paths(sock->ctx) != 1) {
      mupnp_socket_close(sock);
      return false;
    }
    SSL_CTX_set_verify(sock->ctx, SSL_VERIFY_PEER, NULL);
    sock->ssl = SSL_new(sock->ctx);
    if (!sock->ssl) {
      mupnp_socket_close(sock);
      return false;
    }
    X509_VERIFY_PARAM* verify = SSL_get0_param(sock->ssl);
    unsigned char address[16];
    bool isIP = inet_pton(AF_INET, addr, address) == 1 || inet_pton(AF_INET6, addr, address) == 1;
    if ((isIP ? X509_VERIFY_PARAM_set1_ip_asc(verify, addr)
              : X509_VERIFY_PARAM_set1_host(verify, addr, 0))
            != 1
        || (!isIP && SSL_set_tlsext_host_name(sock->ssl, addr) != 1)
        || SSL_set_fd(sock->ssl, mupnp_socket_getid(sock)) != 1
#if defined(MUPNP_SOCKET_POSIX_COOPERATIVE)
        || mupnp_socket_ssl_perform(sock, NULL, 0, 0) != 1
#else
        || SSL_connect(sock->ssl) != 1
#endif
        || SSL_get_verify_result(sock->ssl) != X509_V_OK) {
      int error = errno;
      mupnp_socket_close(sock);
      errno = error;
      return false;
    }
#endif
  }
#endif

  mupnp_log_debug_l4("Leaving...\n");

  return (ret == 0) ? true : false;
}

/****************************************
 * mupnp_socket_read
 ****************************************/

ssize_t mupnp_socket_read(mUpnpSocket* sock, char* buffer, size_t bufferLen)
{
  if (bufferLen == 0)
    return 0;
  ssize_t recvLen;

#if defined(MUPNP_USE_OPENSSL)
  if (mupnp_socket_isssl(sock) == false) {
#endif

#if defined(BTRON) || (defined(TENGINE) && !defined(MUPNP_TENGINE_NET_KASAGO))
    recvLen = so_recv(sock->id, buffer, bufferLen, 0);
#elif defined(TENGINE) && defined(MUPNP_TENGINE_NET_KASAGO)
  recvLen = ka_recv(sock->id, buffer, bufferLen, 0);
#elif defined(ITRON)
  recvLen = tcp_rcv_dat(sock->id, buffer, bufferLen, TMO_FEVR);
#else
#if defined(ESP_PLATFORM) || defined(MUPNP_SOCKET_POSIX_COOPERATIVE)
  int64_t deadline = mupnp_socket_deadline(sock, false);
  bool nonblocking = mupnp_socket_nonblocking(sock);
  do {
    if (!nonblocking && !mupnp_socket_waitready(sock, false, deadline))
      return -1;
#if defined(MUPNP_SOCKET_POSIX_COOPERATIVE)
    recvLen = mupnp_socket_transfer(sock, buffer, bufferLen, false, NULL, NULL, NULL);
#else
    recvLen = recv(sock->id, buffer, bufferLen, MUPNP_SOCKET_IO_FLAGS);
#endif
  } while (!nonblocking && recvLen < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR));
#else
  recvLen = recv(sock->id, buffer, bufferLen, 0);
#endif
#endif

#if defined(MUPNP_USE_OPENSSL)
  }
  else {
#if defined(MUPNP_SOCKET_POSIX_COOPERATIVE)
    recvLen = mupnp_socket_ssl_perform(sock, buffer, bufferLen > INT_MAX ? INT_MAX : (int)bufferLen, 1);
#else
    recvLen = SSL_read(sock->ssl, buffer, bufferLen);
#endif
  }
#endif

  mupnp_log_debug_l4("Entering...\n");

#ifdef SOCKET_DEBUG
  /* Debug output must not write a terminator beyond the caller's byte span. */
  int debugLen = (recvLen > 0) ? (int)((recvLen > INT_MAX) ? INT_MAX : recvLen) : 0;
  mupnp_log_debug_s("r %ld : %.*s\n", (long)recvLen, debugLen, (recvLen > 0) ? buffer : "");
#endif

  mupnp_log_debug_l4("Leaving...\n");

  return recvLen;
}

/****************************************
 * mupnp_socket_write
 ****************************************/

#define MUPNP_NET_SOCKET_SEND_RETRY_CNT 10
#define MUPNP_NET_SOCKET_SEND_RETRY_WAIT_MSEC 20

size_t mupnp_socket_write(mUpnpSocket* sock, const char* cmd, size_t cmdLen)
{
  ssize_t nSent;
  size_t nTotalSent = 0;
  size_t cmdPos = 0;
  int retryCnt = 0;

  mupnp_log_debug_l4("Entering...\n");

  if (cmdLen <= 0)
    return 0;

  do {
#if defined(MUPNP_USE_OPENSSL)
    if (mupnp_socket_isssl(sock) == false) {
#endif

#if defined(BTRON) || (defined(TENGINE) && !defined(MUPNP_TENGINE_NET_KASAGO))
      nSent = so_send(sock->id, (B*)(cmd + cmdPos), cmdLen, 0);
#elif defined(TENGINE) && defined(MUPNP_TENGINE_NET_KASAGO)
    nSent = ka_send(sock->id, (B*)(cmd + cmdPos), cmdLen, 0);
#elif defined(ITRON)
    nSent = tcp_snd_dat(sock->id, cmd + cmdPos, cmdLen, TMO_FEVR);
#else
#if defined(ESP_PLATFORM) || defined(MUPNP_SOCKET_POSIX_COOPERATIVE)
    int64_t deadline = mupnp_socket_deadline(sock, true);
    bool nonblocking = mupnp_socket_nonblocking(sock);
    do {
      if (!nonblocking && !mupnp_socket_waitready(sock, true, deadline))
        return 0;
#if defined(MUPNP_SOCKET_POSIX_COOPERATIVE)
      nSent = mupnp_socket_transfer(sock, (void*)(cmd + cmdPos), cmdLen, true, NULL, NULL, NULL);
#else
      nSent = send(sock->id, cmd + cmdPos, cmdLen, MUPNP_SOCKET_IO_FLAGS);
#endif
    } while (!nonblocking && nSent < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR));
#else
    nSent = send(sock->id, cmd + cmdPos, cmdLen, 0);
#endif
#endif

#if defined(MUPNP_USE_OPENSSL)
    }
    else {
#if defined(MUPNP_SOCKET_POSIX_COOPERATIVE)
      nSent = mupnp_socket_ssl_perform(sock, (void*)(cmd + cmdPos), cmdLen > INT_MAX ? INT_MAX : (int)cmdLen, 2);
      if (nSent < 0 && (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK))
        return 0;
#else
      nSent = SSL_write(sock->ssl, cmd + cmdPos, cmdLen);
#endif
    }
#endif

    /* Try to re-send in case sending has failed */
    if (nSent <= 0) {
      retryCnt++;
      if (MUPNP_NET_SOCKET_SEND_RETRY_CNT < retryCnt) {
        /* Must reset this because otherwise return
                                   value is interpreted as something else than
                                   fault and this function loops forever */
        nTotalSent = 0;
        break;
      }

      mupnp_wait(MUPNP_NET_SOCKET_SEND_RETRY_WAIT_MSEC);
    }
    else {
      nTotalSent += nSent;
      cmdPos += nSent;
      cmdLen -= nSent;
      retryCnt = 0;
    }

  } while (0 < cmdLen);

#ifdef SOCKET_DEBUG
  mupnp_log_debug_s("w %d : %s\n", nTotalSent, ((cmd != NULL) ? cmd : ""));
#endif

  mupnp_log_debug_l4("Leaving...\n");

  return nTotalSent;
}
/****************************************
 * mupnp_socket_readline
 ****************************************/

ssize_t mupnp_socket_readline(mUpnpSocket* sock, char* buffer, size_t bufferLen)
{
  ssize_t readCnt;
  ssize_t readLen;
  char c;

  mupnp_log_debug_l4("Entering...\n");

  readCnt = 0;
  while (readCnt < (bufferLen - 1)) {
    readLen = mupnp_socket_read(sock, &buffer[readCnt], sizeof(char));
    if (readLen <= 0)
      return -1;
    readCnt++;
    if (buffer[readCnt - 1] == MUPNP_SOCKET_LF)
      break;
  }
  buffer[readCnt] = '\0';
  if (buffer[readCnt - 1] != MUPNP_SOCKET_LF) {
    do {
      readLen = mupnp_socket_read(sock, &c, sizeof(char));
      if (readLen <= 0)
        break;
    } while (c != MUPNP_SOCKET_LF);
  }

  mupnp_log_debug_l4("Leaving...\n");

  return readCnt;
}

/****************************************
 * mupnp_socket_skip
 ****************************************/

size_t mupnp_socket_skip(mUpnpSocket* sock, size_t skipLen)
{
  ssize_t readCnt;
  ssize_t readLen;
  char c;

  mupnp_log_debug_l4("Entering...\n");

  readCnt = 0;
  while (readCnt < skipLen) {
    readLen = mupnp_socket_read(sock, &c, sizeof(char));
    if (readLen <= 0)
      break;
    readCnt++;
  }

  mupnp_log_debug_l4("Leaving...\n");

  return readCnt;
}

/****************************************
 * mupnp_socket_sendto
 ****************************************/

size_t mupnp_socket_sendto(mUpnpSocket* sock, const char* addr, int port, const char* data, size_t dataLen)
{
  return mupnp_socket_sendto_observed(sock, addr, port, data, dataLen, NULL);
}

size_t mupnp_socket_sendto_observed(mUpnpSocket* sock, const char* addr, int port,
    const char* data, size_t dataLen, mUpnpSsdpSendCounters* counters)
{
  (void)counters; /* Legacy non-sendto backends do not expose these counts. */
#if defined(BTRON) || defined(TENGINE)
  struct sockaddr_in sockaddr;
#elif defined(ITRON)
  T_IPV4EP dstaddr;
  T_UDP_CCEP udpccep = { 0, { IPV4_ADDRANY, UDP_PORTANY }, (FP)mupnp_socket_udp_callback };
#else
  struct addrinfo* addrInfo;
#endif
  ssize_t sentLen = -1;
  bool isBoundFlag;

  mupnp_log_debug_l4("Entering...\n");

  if (data == NULL)
    return 0;
  if (dataLen <= 0)
    dataLen = mupnp_strlen(data);
  if (dataLen <= 0)
    return 0;

  isBoundFlag = mupnp_socket_isbound(sock);
  sentLen = -1;
#if defined(BTRON) || (defined(TENGINE) && !defined(MUPNP_TENGINE_NET_KASAGO))
  if (mupnp_socket_tosockaddrin(addr, port, &sockaddr, true) == false)
    return -1;
  if (isBoundFlag == false)
    mupnp_socket_setid(sock, so_socket(PF_INET, mupnp_socket_getrawtype(sock), 0));
  if (0 <= sock->id)
    sentLen = so_sendto(sock->id, (B*)data, dataLen, 0, (SOCKADDR*)&sockaddr, sizeof(struct sockaddr_in));
#elif defined(TENGINE) && defined(MUPNP_TENGINE_NET_KASAGO)
  if (mupnp_socket_tosockaddrin(addr, port, &sockaddr, true) == false)
    return -1;
  if (isBoundFlag == false) {
    mupnp_socket_setid(sock, ka_socket(PF_INET, mupnp_socket_getrawtype(sock), mupnp_socket_getprototype(sock)));
    mupnp_socket_setmulticastinterface(sock, NULL);
  }
  if (0 <= sock->id)
    sentLen = ka_sendto(sock->id, data, dataLen, 0, (struct sockaddr*)&sockaddr, sizeof(struct sockaddr_in));
#elif defined(ITRON)
  if (isBoundFlag == false) {
    mupnp_socket_setid(sock, mupnp_socket_getavailableid(mupnp_socket_issocketstream(sock)));
    if (sock->id < 0)
      return false;
    if (udp_cre_cep(sock->id, &udpccep) != E_OK)
      return false;
  }
  dstaddr.ipaddr = ascii_to_ipaddr(addr);
  dstaddr.portno = htons(port);
  sentLen = udp_snd_dat(sock->id, &dstaddr, data, dataLen, TMO_FEVR);
#else
  if (mupnp_socket_tosockaddrinfo(mupnp_socket_getrawtype(sock), addr, port, &addrInfo, true) == false)
    return -1;
  if (isBoundFlag == false)
    mupnp_socket_setid(sock, socket(addrInfo->ai_family, addrInfo->ai_socktype, 0));

  /* Setting multicast time to live in any case to default */
  mupnp_socket_setmulticastttl(sock, MUPNP_NET_SOCKET_MULTICAST_DEFAULT_TTL);

  if (0 <= sock->id) {
#if defined(ESP_PLATFORM) || defined(MUPNP_SOCKET_POSIX_COOPERATIVE)
    int64_t deadline = mupnp_socket_deadline(sock, true);
    bool nonblocking = mupnp_socket_nonblocking(sock);
    do {
      if (!nonblocking && !mupnp_socket_waitready(sock, true, deadline))
        break;
#if defined(MUPNP_SOCKET_POSIX_COOPERATIVE)
      socklen_t length = (socklen_t)addrInfo->ai_addrlen;
      sentLen = mupnp_socket_transfer(sock, (void*)data, dataLen, true, addrInfo->ai_addr, &length, counters);
#else
      sentLen = sendto(sock->id, data, dataLen, MUPNP_SOCKET_IO_FLAGS, addrInfo->ai_addr, addrInfo->ai_addrlen);
    mupnp_ssdp_diagnostic_send_result(counters, sentLen, dataLen);
#endif
    } while (!nonblocking && sentLen < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR));
#else
    sentLen = sendto(sock->id, data, dataLen, 0, addrInfo->ai_addr, addrInfo->ai_addrlen);
    mupnp_ssdp_diagnostic_send_result(counters, sentLen, dataLen);
#endif
  }
  freeaddrinfo(addrInfo);
#endif

  if (isBoundFlag == false)
    mupnp_socket_close(sock);

#ifdef SOCKET_DEBUG
  mupnp_log_debug_s("sentLen : %d\n", sentLen);
#endif

  mupnp_log_debug_l4("Leaving...\n");

#if defined(ESP_PLATFORM)
  return sentLen > 0 ? (size_t)sentLen : 0;
#else
  return sentLen;
#endif
}

/****************************************
 * mupnp_socket_recv
 ****************************************/

ssize_t mupnp_socket_recv(mUpnpSocket* sock, mUpnpDatagramPacket* dgmPkt)
{
  ssize_t recvLen = 0;
  char recvBuf[MUPNP_NET_SOCKET_DGRAM_RECV_BUFSIZE + 1];
  char remoteAddr[MUPNP_NET_SOCKET_MAXHOST];
#if !defined(ESP_PLATFORM)
  char remotePort[MUPNP_NET_SOCKET_MAXSERV];
#endif
  char* localAddr;

#if defined(BTRON) || (defined(TENGINE) && !defined(MUPNP_TENGINE_NET_KASAGO))
  struct sockaddr_in from;
  W fromLen = sizeof(from);
  recvLen = so_recvfrom(sock->id, recvBuf, sizeof(recvBuf) - 1, 0, (struct sockaddr*)&from, &fromLen);
#elif defined(TENGINE) && defined(MUPNP_TENGINE_NET_KASAGO)
  struct sockaddr_in from;
  int fromLen = sizeof(from);
  recvLen = ka_recvfrom(sock->id, recvBuf, sizeof(recvBuf) - 1, 0, (struct sockaddr*)&from, &fromLen);
#elif defined(ITRON)
  T_IPV4EP remoteHost;
  recvLen = udp_rcv_dat(sock->id, &remoteHost, recvBuf, sizeof(recvBuf) - 1, TMO_FEVR);
#else
  struct sockaddr_storage from;
  socklen_t fromLen = sizeof(from);
#if defined(ESP_PLATFORM) || defined(MUPNP_SOCKET_POSIX_COOPERATIVE)
  int64_t deadline = mupnp_socket_deadline(sock, false);
  bool nonblocking = mupnp_socket_nonblocking(sock);
  do {
    if (!nonblocking && !mupnp_socket_waitready(sock, false, deadline))
      return -1;
    fromLen = sizeof(from);
#if defined(MUPNP_SOCKET_POSIX_COOPERATIVE)
    recvLen = mupnp_socket_transfer(sock, recvBuf, sizeof(recvBuf) - 1, false, (struct sockaddr*)&from, &fromLen, NULL);
#else
    recvLen = recvfrom(sock->id, recvBuf, sizeof(recvBuf) - 1, MUPNP_SOCKET_IO_FLAGS, (struct sockaddr*)&from, &fromLen);
#endif
  } while (!nonblocking && recvLen < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR));
#else
  recvLen = recvfrom(sock->id, recvBuf, sizeof(recvBuf) - 1, 0, (struct sockaddr*)&from, &fromLen);
#endif
#endif

  mupnp_log_debug_l4("Entering...\n");

  if (recvLen <= 0)
    return recvLen;

  recvBuf[recvLen] = '\0';
  mupnp_socket_datagram_packet_setdata(dgmPkt, recvBuf);

  mupnp_socket_datagram_packet_setlocalport(dgmPkt, mupnp_socket_getport(sock));
  mupnp_socket_datagram_packet_setremoteaddress(dgmPkt, "");
  mupnp_socket_datagram_packet_setremoteport(dgmPkt, 0);

#if defined(BTRON) || (defined(TENGINE) && !defined(MUPNP_TENGINE_NET_KASAGO))
  mupnp_socket_datagram_packet_setlocaladdress(dgmPkt, mupnp_socket_getaddress(sock));
  mupnp_socket_datagram_packet_setremoteaddress(dgmPkt, inet_ntoa(from.sin_addr));
  mupnp_socket_datagram_packet_setremoteport(dgmPkt, ntohl(from.sin_port));
#elif defined(TENGINE) && defined(MUPNP_TENGINE_NET_KASAGO)
  mupnp_socket_datagram_packet_setlocaladdress(dgmPkt, mupnp_socket_getaddress(sock));
  ka_tfInetToAscii((unsigned long)from.sin_addr.s_addr, remoteAddr);
  mupnp_socket_datagram_packet_setremoteaddress(dgmPkt, remoteAddr);
  mupnp_socket_datagram_packet_setremoteport(dgmPkt, ka_ntohl(from.sin_port));
#elif defined(ITRON)
  mupnp_socket_datagram_packet_setlocaladdress(dgmPkt, mupnp_socket_getaddress(sock));
  ipaddr_to_ascii(remoteAddr, remoteHost.ipaddr);
  mupnp_socket_datagram_packet_setremoteaddress(dgmPkt, remoteAddr);
  mupnp_socket_datagram_packet_setremoteport(dgmPkt, ntohs(remoteHost.portno));
#else
#if defined(ESP_PLATFORM)
  struct sockaddr_in* from4 = (struct sockaddr_in*)&from;
  if (inet_ntop(AF_INET, &from4->sin_addr, remoteAddr, sizeof(remoteAddr))) {
    mupnp_socket_datagram_packet_setremoteaddress(dgmPkt, remoteAddr);
    mupnp_socket_datagram_packet_setremoteport(dgmPkt, ntohs(from4->sin_port));
  }
#else
  if (getnameinfo((struct sockaddr*)&from, fromLen, remoteAddr, sizeof(remoteAddr), remotePort, sizeof(remotePort), (NI_NUMERICHOST | NI_NUMERICSERV)) == 0) {
    mupnp_socket_datagram_packet_setremoteaddress(dgmPkt, remoteAddr);
    mupnp_socket_datagram_packet_setremoteport(dgmPkt, atoi(remotePort));
  }
#endif
#endif

#if !defined(BTRON) && !defined(ITRON) && !defined(ITRON)
  localAddr = mupnp_net_selectaddr((struct sockaddr*)&from);
  mupnp_socket_datagram_packet_setlocaladdress(dgmPkt, localAddr);
  free(localAddr);
#endif

  mupnp_log_debug_l4("Leaving...\n");

  return recvLen;
}

/****************************************
 * mupnp_socket_setreuseaddress
 ****************************************/

bool mupnp_socket_setreuseaddress(mUpnpSocket* sock, bool flag)
{
  int sockOptRet;
#if defined(BTRON) || (defined(TENGINE) && !defined(MUPNP_TENGINE_NET_KASAGO))
  B optval
#elif defined(TENGINE) && defined(MUPNP_TENGINE_NET_KASAGO)
  int optval;
#elif defined(WIN32)
  bool optval;
#else
  int optval;
#endif

      mupnp_log_debug_l4("Entering...\n");

#if defined(BTRON) || (defined(TENGINE) && !defined(MUPNP_TENGINE_NET_KASAGO))
  optval = (flag == true) ? 1 : 0;
  sockOptRet = so_setsockopt(sock->id, SOL_SOCKET, SO_REUSEADDR, (B*)&optval, sizeof(optval));
#elif defined(TENGINE) && defined(MUPNP_TENGINE_NET_KASAGO)
  optval = (flag == true) ? 1 : 0;
  sockOptRet = ka_setsockopt(sock->id, SOL_SOCKET, SO_REUSEADDR, (const char*)&optval, sizeof(optval));
#elif defined(ITRON)
  /**** Not Implemented for NORTi ***/
  sockOptRet = -1;
#elif defined(WIN32)
  optval = (flag == true) ? 1 : 0;
  sockOptRet = setsockopt(sock->id, SOL_SOCKET, SO_REUSEADDR, (const char*)&optval, sizeof(optval));
#else
  optval = (flag == true) ? 1 : 0;
  sockOptRet = setsockopt(sock->id, SOL_SOCKET, SO_REUSEADDR, (const char*)&optval, sizeof(optval));
#if defined(USE_SO_REUSEPORT) || defined(TARGET_OS_MAC) || defined(TARGET_OS_IPHONE)
  /* SO_REUSEPORT lets several datagram sockets share the SSDP multicast port.
     On a stream socket it would also let a second listener bind the same
     port, so stream sockets get SO_REUSEADDR only (rebinding over
     TIME_WAIT). */
  if (sockOptRet == 0 && mupnp_socket_isdatagramstream(sock)) {
    sockOptRet = setsockopt(sock->id, SOL_SOCKET, SO_REUSEPORT, (const char*)&optval, sizeof(optval));
  }
#endif
#endif
  mupnp_log_debug_l4("Leaving...\n");

  return (sockOptRet == 0) ? true : false;
}

/****************************************
 * mupnp_socket_setmulticastttl
 ****************************************/

bool mupnp_socket_setmulticastttl(mUpnpSocket* sock, int ttl)
{
  int sockOptRet;
  unsigned int len = 0;

  mupnp_log_debug_l4("Entering...\n");

#if defined(BTRON) || (defined(TENGINE) && !defined(MUPNP_TENGINE_NET_KASAGO))
  sockOptRet = so_setsockopt(sock->id, IPPROTO_IP, IP_MULTICAST_TTL, (B*)&ttl, sizeof(ttl));
#elif defined(TENGINE) && defined(MUPNP_TENGINE_NET_KASAGO)
  sockOptRet = ka_setsockopt(sock->id, IPPROTO_IP, IP_MULTICAST_TTL, (const char*)&ttl, sizeof(ttl));
#elif defined(ITRON)
  /**** Not Implemented for NORTi ***/
  sockOptRet = -1;
#elif defined(WIN32)
  sockOptRet = setsockopt(sock->id, IPPROTO_IP, IP_MULTICAST_TTL, (const char*)&ttl, sizeof(ttl));
#else
  mupnp_log_debug("Setting multicast time to live to %d\n", ttl);
  sockOptRet = setsockopt(sock->id, IPPROTO_IP, IP_MULTICAST_TTL, (const unsigned char*)&ttl, sizeof(ttl));
  if (sockOptRet != 0) {
    mupnp_log_debug("setsockopt() failed with errno %d: %s, fd:%d\n", errno, strerror(errno), sock->id);
  }
  else {
    len = sizeof(ttl);
    getsockopt(sock->id, IPPROTO_IP, IP_MULTICAST_TTL, &ttl, (socklen_t*)&len);
    mupnp_log_debug("Multicast time to live is %i\n", ttl);
  }
#endif
  mupnp_log_debug_l4("Leaving...\n");

  return (sockOptRet == 0) ? true : false;
}

/****************************************
 * mupnp_socket_settimeout
 ****************************************/

bool mupnp_socket_settimeout(mUpnpSocket* sock, int sec)
{
  bool success;

  mupnp_log_debug_l4("Entering...\n");

  if (!sock || sec < 0)
    return false;

#if defined(BTRON) || defined(TENGINE) || defined(ITRON)
  /* Not implemented for these platforms. */
  success = false;
#else
  sock->timeout = sec;
#if defined(ESP_PLATFORM)
  /* ESP-IDF sockets are nonblocking and honour sock->timeout while polling. */
  success = true;
#else
  /* The descriptor may not exist yet (a client socket is created inside
     mupnp_socket_connect()); mupnp_socket_setid() applies it later. */
  success = (mupnp_socket_isbound(sock) == true) ? mupnp_socket_applytimeout(sock) : true;
#endif
#endif

  mupnp_log_debug_l4("Leaving...\n");

  return success;
}

/****************************************
 * mupnp_socket_joingroup
 ****************************************/

#if defined(TENGINE) && defined(MUPNP_TENGINE_NET_KASAGO)

bool mupnp_socket_joingroup(mUpnpSocket* sock, const char* mcastAddr, const char* ifAddr)
{
  struct ip_mreq ipmr;
  u_long ifInetAddr = ka_inet_addr(ifAddr);

  bool joinSuccess;
  int sockOptRetCode;

  mupnp_log_debug_l4("Entering...\n");

  joinSuccess = true;

  ka_inet_pton(AF_INET, mcastAddr, &(ipmr.imr_multiaddr));
  memcpy(&ipmr.imr_interface, &ifInetAddr, sizeof(struct in_addr));
  sockOptRetCode = ka_setsockopt(sock->id, IP_PROTOIP, IPO_ADD_MEMBERSHIP, (char*)&ipmr, sizeof(ipmr));

  if (sockOptRetCode != 0)
    joinSuccess = false;

  mupnp_string_setvalue(sock->ipaddr, (joinSuccess == true) ? ifAddr : NULL);

  mupnp_log_debug_l4("Leaving...\n");

  return joinSuccess;
}

#elif defined(BTRON) || (defined(TENGINE) && !defined(MUPNP_TENGINE_NET_KASAGO))

bool mupnp_socket_joingroup(mUpnpSocket* sock, char* mcastAddr, char* ifAddr)
{
  mupnp_log_debug_l4("Entering...\n");

  mupnp_log_debug_l4("Leaving...\n");

  /**** Not Suppoted ****/
  return true;
}

#elif defined(ITRON)

bool mupnp_socket_joingroup(mUpnpSocket* sock, char* mcastAddr, char* ifAddr)
{
  mupnp_log_debug_l4("Entering...\n");

  UW optval;
  ER ret;

  optval = ascii_to_ipaddr(mcastAddr);
  ret = udp_set_opt(sock->id, IP_ADD_MEMBERSHIP, &optval, sizeof(optval));

  mupnp_log_debug_l4("Leaving...\n");

  return (ret == E_OK) ? true : false;
}
#else

bool mupnp_socket_joingroup(mUpnpSocket* sock, const char* mcastAddr, const char* ifAddr)
{
#if defined(ESP_PLATFORM)
  struct ip_mreq membership;
  if (!mcastAddr || !ifAddr || inet_pton(AF_INET, mcastAddr, &membership.imr_multiaddr) != 1 || inet_pton(AF_INET, ifAddr, &membership.imr_interface) != 1)
    return false;
  if (setsockopt(sock->id, IPPROTO_IP, IP_MULTICAST_IF, &membership.imr_interface, sizeof(membership.imr_interface)) != 0)
    return false;
  return setsockopt(sock->id, IPPROTO_IP, IP_ADD_MEMBERSHIP, &membership, sizeof(membership)) == 0;
#else
  struct addrinfo hints;
  struct addrinfo *mcastAddrInfo, *ifAddrInfo;

  /**** for IPv6 ****/
  struct ipv6_mreq ipv6mr;
  struct sockaddr_in6 toaddr6, ifaddr6;
  int scopeID;

  /**** for IPv4 ****/
  struct ip_mreq ipmr;
  struct sockaddr_in toaddr, ifaddr;

  bool joinSuccess;
  int sockOptRetCode;

  mupnp_log_debug_l4("Entering...\n");

  memset(&hints, 0, sizeof(hints));
  hints.ai_flags = AI_NUMERICHOST | AI_PASSIVE;

  if (getaddrinfo(mcastAddr, NULL, &hints, &mcastAddrInfo) != 0)
    return false;

  if (getaddrinfo(ifAddr, NULL, &hints, &ifAddrInfo) != 0) {
    freeaddrinfo(mcastAddrInfo);
    return false;
  }

  joinSuccess = true;

  if (mupnp_net_isipv6address(mcastAddr) == true) {
    memcpy(&toaddr6, mcastAddrInfo->ai_addr, sizeof(struct sockaddr_in6));
    memcpy(&ifaddr6, ifAddrInfo->ai_addr, sizeof(struct sockaddr_in6));
    ipv6mr.ipv6mr_multiaddr = toaddr6.sin6_addr;
    scopeID = mupnp_net_getipv6scopeid(ifAddr);
    ipv6mr.ipv6mr_interface = scopeID /*if_nametoindex*/;

    sockOptRetCode = setsockopt(sock->id, IPPROTO_IPV6, IPV6_MULTICAST_IF, (char*)&scopeID, sizeof(scopeID));

    if (sockOptRetCode != 0)
      joinSuccess = false;

    sockOptRetCode = setsockopt(sock->id, IPPROTO_IPV6, IPV6_JOIN_GROUP, (char*)&ipv6mr, sizeof(ipv6mr));

    if (sockOptRetCode != 0)
      joinSuccess = false;
  }
  else {
    memcpy(&toaddr, mcastAddrInfo->ai_addr, sizeof(struct sockaddr_in));
    memcpy(&ifaddr, ifAddrInfo->ai_addr, sizeof(struct sockaddr_in));
    memcpy(&ipmr.imr_multiaddr.s_addr, &toaddr.sin_addr, sizeof(struct in_addr));
    memcpy(&ipmr.imr_interface.s_addr, &ifaddr.sin_addr, sizeof(struct in_addr));
    sockOptRetCode = setsockopt(sock->id, IPPROTO_IP, IP_MULTICAST_IF, (char*)&ipmr.imr_interface.s_addr, sizeof(struct in_addr));
    if (sockOptRetCode != 0)
      joinSuccess = false;
    sockOptRetCode = setsockopt(sock->id, IPPROTO_IP, IP_ADD_MEMBERSHIP, (char*)&ipmr, sizeof(ipmr));

    if (sockOptRetCode != 0)
      joinSuccess = false;
  }

  freeaddrinfo(mcastAddrInfo);
  freeaddrinfo(ifAddrInfo);

  mupnp_log_debug_l4("Leaving...\n");

  return joinSuccess;
#endif
}

#endif

/****************************************
 * mupnp_socket_tosockaddrin
 ****************************************/

#if !defined(ITRON)

bool mupnp_socket_tosockaddrin(const char* addr, int port, struct sockaddr_in* sockaddr, bool isBindAddr)
{
  mupnp_log_debug_l4("Entering...\n");

  mupnp_socket_startup();

  memset(sockaddr, 0, sizeof(struct sockaddr_in));

#if defined(TENGINE) && defined(MUPNP_TENGINE_NET_KASAGO)
  sockaddr->sin_family = AF_INET;
  sockaddr->sin_addr.s_addr = ka_htonl(INADDR_ANY);
  sockaddr->sin_port = ka_htons((unsigned short)port);
#else
  sockaddr->sin_family = AF_INET;
  sockaddr->sin_addr.s_addr = htonl(INADDR_ANY);
  sockaddr->sin_port = htons((unsigned short)port);
#endif

  if (isBindAddr == true) {
#if defined(BTRON) || (defined(TENGINE) && !defined(MUPNP_TENGINE_NET_KASAGO))
    sockaddr->sin_addr.s_addr = inet_addr(addr);
    if (sockaddr->sin_addr.s_addr == -1 /*INADDR_NONE*/) {
      struct hostent hent;
      B hostBuf[HBUFLEN];
      if (so_gethostbyname((B*)addr, &hent, hostBuf) != 0)
        return false;
      memcpy(&(sockaddr->sin_addr), hent.h_addr, hent.h_length);
    }
#elif defined(TENGINE) && defined(MUPNP_TENGINE_NET_KASAGO)
    sockaddr->sin_addr.s_addr = ka_inet_addr(addr);
#else
    sockaddr->sin_addr.s_addr = inet_addr(addr);
    if (sockaddr->sin_addr.s_addr == INADDR_NONE) {
      struct hostent* hent = gethostbyname(addr);
      if (hent == NULL)
        return false;
      memcpy(&(sockaddr->sin_addr), hent->h_addr, hent->h_length);
    }
#endif
  }

  mupnp_log_debug_l4("Leaving...\n");

  return true;
}
#endif

/****************************************
 * mupnp_socket_tosockaddrinfo
 ****************************************/

#if !defined(BTRON) && !defined(ITRON) && !defined(TENGINE)

bool mupnp_socket_tosockaddrinfo(int sockType, const char* addr, int port, struct addrinfo** addrInfo, bool isBindAddr)
{
#if defined(TENGINE) && defined(MUPNP_TENGINE_NET_KASAGO)
  struct addrinfo hints;
  char portStr[32];
#else
  struct addrinfo hints;
  char portStr[32];
  int errorn;
#endif

  mupnp_log_debug_l4("Entering...\n");

  mupnp_socket_startup();

#if defined(TENGINE) && defined(MUPNP_TENGINE_NET_KASAGO)
  memset(&hints, 0, sizeof(struct addrinfo));
  hints.ai_socktype = sockType;
  hints.ai_flags = 0; /*AI_NUMERICHOST | AI_PASSIVE*/
  ;
  sprintf(portStr, "%d", port);
  if (ka_getaddrinfo(addr, portStr, &hints, addrInfo) != 0)
    return false;
  if (isBindAddr == true)
    return true;
  hints.ai_family = (*addrInfo)->ai_family;
  ka_freeaddrinfo(*addrInfo);
  if (ka_getaddrinfo(NULL, portStr, &hints, addrInfo) != 0)
    return false;
  return true;
#else
  memset(&hints, 0, sizeof(struct addrinfo));
  hints.ai_socktype = sockType;
#if defined(ESP_PLATFORM)
  hints.ai_family = AF_INET;
  if (!addr)
    addr = "0.0.0.0";
#endif
  hints.ai_flags = /*AI_NUMERICHOST | */ AI_PASSIVE;
  sprintf(portStr, "%d", port);
  mupnp_log_debug("Address: %s, port: %s\n", addr, portStr);
  if ((errorn = getaddrinfo(addr, portStr, &hints, addrInfo)) != 0) {
#if !defined(WINCE) && !defined(ESP_PLATFORM)
    mupnp_log_debug_s("ERROR: %s\n", gai_strerror(errorn));
    mupnp_log_debug_s("SERROR: %s\n", strerror(errno));
#endif
    return false;
  }
  if (isBindAddr == true)
    return true;
  hints.ai_family = (*addrInfo)->ai_family;
  freeaddrinfo(*addrInfo);
#if defined(ESP_PLATFORM)
  if ((errorn = getaddrinfo("0.0.0.0", portStr, &hints, addrInfo)) != 0) {
#else
  if ((errorn = getaddrinfo(NULL, portStr, &hints, addrInfo)) != 0) {
#endif
#if !defined(WINCE) && !defined(ESP_PLATFORM)
    mupnp_log_debug_s("ERROR: %s\n", gai_strerror(errorn));
    mupnp_log_debug_s("SERROR: %s\n", strerror(errno));
#endif
    return false;
  }
  return true;
#endif
}

#endif

/****************************************
 * mupnp_socket_setmulticastinterface
 ****************************************/

#if defined(TENGINE) && defined(MUPNP_TENGINE_NET_KASAGO)

bool mupnp_socket_setmulticastinterface(mUpnpSocket* sock, char* ifaddr)
{
  struct sockaddr_in sockaddr;
  bool sockAddrSuccess;
  int optSuccess;
  mUpnpNetworkInterfaceList* netIfList;
  mUpnpNetworkInterface* netIf;
  int netIfCnt;

  mupnp_log_debug_l4("Entering...\n");

  netIfList = NULL;
  if (mupnp_strlen(ifaddr) <= 0) {
    netIfList = mupnp_net_interfacelist_new();
    netIfCnt = mupnp_net_gethostinterfaces(netIfList);
    if (netIfCnt <= 0) {
      mupnp_net_interfacelist_delete(netIfList);
      return false;
    }
    netIf = mupnp_net_interfacelist_gets(netIfList);
    ifaddr = mupnp_net_interface_getaddress(netIf);
  }

  sockAddrSuccess = mupnp_socket_tosockaddrin(ifaddr, 0, &sockaddr, true);
  if (netIfList != NULL)
    mupnp_net_interfacelist_delete(netIfList);
  if (sockAddrSuccess == false)
    return false;

  optSuccess = ka_setsockopt(sock->id, IP_PROTOIP, IPO_MULTICAST_IF, (const char*)&sockaddr.sin_addr, sizeof(sockaddr.sin_addr));
  if (optSuccess != 0)
    return false;

  mupnp_log_debug_l4("Leaving...\n");

  return true;
}

#endif

/****************************************
 * mupnp_socket_getavailableid
 ****************************************/

#if defined(MUPNP_NET_USE_SOCKET_LIST)

static int mupnp_socket_getavailableid(int type)
{
  mUpnpSocket* sock;
  int id;
  bool isIDUsed;

  mupnp_log_debug_l4("Entering...\n");

  id = 0;
  do {
    id++;
    isIDUsed = false;
    for (sock = mupnp_socketlist_gets(socketList); sock != NULL; sock = mupnp_socket_next(sock)) {
      if (mupnp_socket_gettype(sock) != type)
        continue;
      if (mupnp_socket_getid(sock) == id) {
        isIDUsed = true;
        break;
      }
    }
  } while (isIDUsed != false);

  mupnp_log_debug_l4("Leaving...\n");

  return id;
}

#endif

/****************************************
 * mupnp_socket_getavailableid
 ****************************************/

#if defined(MUPNP_NET_USE_SOCKET_LIST)

#define MUPNP_NET_SOCKET_MIN_SOCKET_PORT 50000

static int mupnp_socket_getavailableport()
{
  mUpnpSocket* sock;
  int port;
  bool isPortUsed;

  mupnp_log_debug_l4("Entering...\n");

  port = MUPNP_NET_SOCKET_MIN_SOCKET_PORT - 1;
  do {
    port++;
    isPortUsed = false;
    for (sock = mupnp_socketlist_gets(socketList); sock != NULL; sock = mupnp_socket_next(sock)) {
      if (mupnp_socket_getport(sock) == port) {
        isPortUsed = true;
        break;
      }
    }
  } while (isPortUsed != false);

  mupnp_log_debug_l4("Leaving...\n");

  return port;
}

#endif

/****************************************
 * mupnp_socket_*windowbuffer (ITRON)
 ****************************************/

#if defined(ITRON)

bool mupnp_socket_initwindowbuffer(mUpnpSocket* sock)
{
  mupnp_log_debug_l4("Entering...\n");

  if (sock->sendWinBuf == NULL)
    sock->sendWinBuf = (char*)malloc(sizeof(UH) * MUPNP_NET_SOCKET_WINDOW_BUFSIZE);
  if (sock->sendWinBuf == NULL)
    sock->recvWinBuf = (char*)malloc(sizeof(UH) * MUPNP_NET_SOCKET_WINDOW_BUFSIZE);

  mupnp_log_debug_l4("Leaving...\n");

  if ((NULL == sock->sendWinBuf) || (NULL == sock->sendWinBuf)) {
    mupnp_log_debug_s("Memory allocation failure!\n");
    return false;
  }
  else
    return true;
}

bool mupnp_socket_freewindowbuffer(mUpnpSocket* sock)
{
  mupnp_log_debug_l4("Entering...\n");

  if (sock->sendWinBuf != NULL)
    free(sock->sendWinBuf);
  if (sock->sendWinBuf != NULL)
    free(sock->recvWinBuf);

  mupnp_log_debug_l4("Leaving...\n");
}

#endif

/****************************************
 * mupnp_socket_*_callback (ITRON)
 ****************************************/

#if defined(ITRON)

static ER mupnp_socket_udp_callback(ID cepid, FN fncd, VP parblk)
{
  mupnp_log_debug_l4("Entering...\n");

  return E_OK;

  mupnp_log_debug_l4("Leaving...\n");
}

static ER mupnp_socket_tcp_callback(ID cepid, FN fncd, VP parblk)
{
  mupnp_log_debug_l4("Entering...\n");

  return E_OK;

  mupnp_log_debug_l4("Leaving...\n");
}

#endif

/****************************************
 * mupnp_socket_getavailablelocaladdress (ITRON)
 ****************************************/

#if defined(ITRON)

static bool mupnp_socket_getavailablelocaladdress(T_IPV4EP* localAddr)
{
  ER ret;
  char* ifAddr;
  int localPort;

  mupnp_log_debug_l4("Entering...\n");

  mUpnpNetworkInterfaceList* netIfList;
  mUpnpNetworkInterface* netIf;
  int netIfCnt;
  netIfList = mupnp_net_interfacelist_new();
  netIfCnt = mupnp_net_gethostinterfaces(netIfList);
  if (netIfCnt <= 0) {
    mupnp_net_interfacelist_delete(netIfList);
    return false;
  }
  netIf = mupnp_net_interfacelist_gets(netIfList);
  ifAddr = mupnp_net_interface_getaddress(netIf);
  localPort = mupnp_socket_getavailableport();
  localAddr->ipaddr = ascii_to_ipaddr(ifAddr);
  localAddr->portno = htons(localPort);
  mupnp_net_interfacelist_delete(netIfList);

  return false;
}
#endif

#if defined(WIN32)
/****************************************
 * mupnp_socket_getlasterror (WIN32)
 ****************************************/
int mupnp_socket_getlasterror()
{
  return WSAGetLastError();
};
#endif

/* Internal SSDP diagnostic plumbing; carries counts only, never packet data. */
#ifndef MUPNP_SSDP_DIAGNOSTICS_INTERNAL_H
#define MUPNP_SSDP_DIAGNOSTICS_INTERNAL_H

#include <mupnp/ssdp/ssdp_server.h>

#ifdef __cplusplus
extern "C" {
#endif

#define MUPNP_SSDP_DIAGNOSTIC_LIMIT 1000000u
typedef struct {
  unsigned attempted;
  unsigned succeeded;
  unsigned failed;
} mUpnpSsdpSendCounters;

enum {
  MUPNP_SSDP_DIAGNOSTIC_READY,
  MUPNP_SSDP_DIAGNOSTIC_EXIT,
  MUPNP_SSDP_DIAGNOSTIC_START_FAILURE,
  MUPNP_SSDP_DIAGNOSTIC_DATAGRAM
};

typedef void (*mUpnpSsdpDiagnosticObserver)(void*, int);

static inline void mupnp_ssdp_diagnostic_add(unsigned* count, unsigned increment)
{
  const unsigned available = MUPNP_SSDP_DIAGNOSTIC_LIMIT - *count;
  *count += increment < available ? increment : available;
}

static inline void mupnp_ssdp_diagnostic_send_result(mUpnpSsdpSendCounters* counters,
    ssize_t sent, size_t expected)
{
  if (!counters)
    return;
  mupnp_ssdp_diagnostic_add(&counters->attempted, 1);
  mupnp_ssdp_diagnostic_add(sent >= 0 && (size_t)sent == expected ?
      &counters->succeeded : &counters->failed, 1);
}

size_t mupnp_socket_sendto_observed(mUpnpSocket*, const char*, int, const char*, size_t,
    mUpnpSsdpSendCounters*);
ssize_t mupnp_httpu_socket_recv_observed(mUpnpHttpUSocket*, mUpnpSSDPPacket*,
    mUpnpSsdpDiagnosticObserver, void*);
bool mupnp_ssdpresponse_server_post_observed(mUpnpSSDPResponseServer*, mUpnpSSDPRequest*,
    mUpnpSsdpSendCounters*);
bool mupnp_ssdpresponse_serverlist_post_observed(mUpnpSSDPResponseServerList*, mUpnpSSDPRequest*,
    mUpnpSsdpSendCounters*);
bool mupnp_ssdpresponse_serverlist_start_observed(mUpnpSSDPResponseServerList*, unsigned*);
#ifdef __cplusplus
}
#endif
#endif

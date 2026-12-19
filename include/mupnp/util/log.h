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

#ifndef _MUPNP_UTIL_LOG_H_
#define _MUPNP_UTIL_LOG_H_

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define MAX_LOG_STRING 2048

/* Message masks and descriptions */
#define SEV_UNKNOWN_S "Unknown"

#define SEV_ERROR 1
#define SEV_ERROR_S "Error"

#define SEV_WARNING 2
#define SEV_WARNING_S "Warning"

#define SEV_INFO 4
#define SEV_INFO_S "Info"

#define SEV_DEBUG_L1 8
#define SEV_DEBUG_L1_S "Debug (general)"

#define SEV_DEBUG_L2 16
#define SEV_DEBUG_L2_S "Debug (stack)"

#define SEV_DEBUG_L3 32
#define SEV_DEBUG_L3_S "Debug (application)"

/* Low level debug messages like when printing out (important) function
 * entry/leaving points */
#define SEV_DEBUG_L4 64
#define SEV_DEBUG_L4_S "Debug (low level L4)"

/* Low level debug messages to be used e.g. when printing out less important
 * function entry/leaving points */
#define SEV_DEBUG_L5 128
#define SEV_DEBUG_L5_S "Debug (low level L5)"

/* Mask for all message types */
#define SEV_ALL (SEV_ERROR | SEV_WARNING | SEV_INFO | SEV_DEBUG_L1 | SEV_DEBUG_L2 | SEV_DEBUG_L3 | SEV_DEBUG_L4 | SEV_DEBUG_L5)

/* Source-location arguments are retained for C ABI compatibility.
 * JSONL output does not include source-location information. */
void mupnp_log_print(int severity, const char* file, int lineN, const char* function, const char* format, ...);
void mupnp_log_set_separator(const char* s);

/* Target defines a file or stdout/stderr, in future it may also
 * contain special targets like network addresses etc.
 */
int mupnp_log_add_target(const char* target, int severityMask);
int mupnp_log_clear_targets(void);
/* One process-wide JSONL callback. On success, the logger owns context and
 * calls release after this target is replaced/cleared and callbacks finish.
 * Callbacks borrow the line only for their duration; enqueue without waiting.
 * A callback may reconfigure logging, but nested records are not redelivered
 * to the same callback on the same thread. Pass NULL to clear the handler. */
typedef void (*mUpnpLogJSONLHandler)(const char* line, size_t size, void* context);
typedef void (*mUpnpLogContextRelease)(void* context);
int mupnp_log_set_jsonl_handler(mUpnpLogJSONLHandler handler, void* context,
    mUpnpLogContextRelease release, int severityMask, int shareSafeOnly);

/* Internal discovery trace; arguments other than ids/status are library literals. */
uint64_t mupnp_log_next_diagnostic_id(void);
int mupnp_log_discovery_enabled(void);
typedef struct {
  uint64_t scope;
  uint64_t scan;
  uint64_t candidate;
  const char* event;
  const char* outcome;
  const char* reason;
  int httpStatus;
} mUpnpLogDiscoveryEvent;
void mupnp_log_discovery_event(int severity, const mUpnpLogDiscoveryEvent* event);
void mupnp_log_discovery_event_with_origin(int severity, const mUpnpLogDiscoveryEvent* event, const char* origin);

/* End-of-scan transport counters, independent of candidate logging. */
typedef enum {
  MUPNP_SSDP_LISTENER_NOT_STARTED,
  MUPNP_SSDP_LISTENER_UNKNOWN,
  MUPNP_SSDP_LISTENER_FAILED,
  MUPNP_SSDP_LISTENER_READY
} mUpnpLogSsdpListenerState;

typedef struct {
  uint64_t scope;
  uint64_t scan;
  unsigned searchCalls;
  unsigned sendAttempted;
  unsigned sendSucceeded;
  unsigned sendFailed;
  unsigned responsesObserved;
  int sendAvailable;
  mUpnpLogSsdpListenerState listenerState;
} mUpnpLogSsdpTransportSummary;
void mupnp_log_ssdp_transport_summary(const mUpnpLogSsdpTransportSummary* summary);


/* The macro checks the runtime target mask before evaluating message
 * arguments. This works in both C and C++ without source-location support. */
int mupnp_log_is_enabled(int severity);
#define MUPNP_LOG_AT(severity, ...) do { \
  if (mupnp_log_is_enabled(severity)) \
    mupnp_log_print((severity), NULL, 0, NULL, __VA_ARGS__); \
} while (0)
#define mupnp_log_error(...) MUPNP_LOG_AT(SEV_ERROR, __VA_ARGS__)
#define mupnp_log_warning(...) MUPNP_LOG_AT(SEV_WARNING, __VA_ARGS__)
#define mupnp_log_info(...) MUPNP_LOG_AT(SEV_INFO, __VA_ARGS__)
#define mupnp_log_debug(...) MUPNP_LOG_AT(SEV_DEBUG_L1, __VA_ARGS__)
#define mupnp_log_debug_s(...) MUPNP_LOG_AT(SEV_DEBUG_L2, __VA_ARGS__)
#define mupnp_log_debug_a(...) MUPNP_LOG_AT(SEV_DEBUG_L3, __VA_ARGS__)
#define mupnp_log_debug_l4(...) MUPNP_LOG_AT(SEV_DEBUG_L4, __VA_ARGS__)
#define mupnp_log_debug_l5(...) MUPNP_LOG_AT(SEV_DEBUG_L5, __VA_ARGS__)

#ifdef __cplusplus
} /* extern "C" */
#endif

#endif /* __CLOG_H */
